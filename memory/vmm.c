#include <stdint.h>

#include "vmm.h"
#include "biteos_config.h"

#if !BITEOS_SELFTEST
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#include "pmm.h"
#include "serial.h"
#include "spinlock.h"
#include "tlb.h"


/*
 * ============================================================
 * VMM internal configuration
 * ============================================================
 */

#define VMM_TABLE_ENTRIES 512ULL

#define VMM_TABLE_PML4 1ULL
#define VMM_TABLE_PDPT 2ULL
#define VMM_TABLE_PD   3ULL
#define VMM_TABLE_PT   4ULL


/*
 * ============================================================
 * Global VMM state
 * ============================================================
 */

static uint64_t *pml4;

static uint64_t kernel_pml4_physical;

static int direct_map_ready;

static uint64_t owned_table_count;

/*
 * VMM global lock.
 *
 * Serializes page-table walks/mutations that touch shared kernel
 * tables, owned_table_count, and concurrent map/unmap of the same
 * PML4 (heap growth, kstack map/unmap, address_space create/teardown
 * via the reaper).
 *
 * IRQ-safe: same rationale as pmm_lock (context-switch reaper / SMP).
 *
 * Ordering: heap_lock -> as_table_lock -> vmm_lock -> pmm_lock.
 * allocate_table()/release_table() call PMM while the caller already
 * holds vmm_lock; PMM never takes vmm_lock.
 */
static spinlock_t vmm_lock = SPINLOCK_INITIALIZER;



/*
 * ============================================================
 * Assembly helpers
 * ============================================================
 */

static uint64_t get_current_cr3(void)
{
    uint64_t value;

    __asm__ __volatile__(
        "mov %%cr3, %0"
        : "=r"(value)
    );

    return value & VMM_PAGE_ADDRESS_MASK;
}


/*
 * Local INVLPG only.
 *
 * Inter-CPU shootdown lives in tlb_shootdown_page() (Fixed IPI
 * vector 49 + ACK). That closes the 5fa6a55 residual: shared
 * higher-half PTE invalidation must flush remote TLBs before
 * the backing page may be reused.
 *
 * Call tlb_shootdown_page() only AFTER releasing vmm_lock so a
 * remote CPU spinning on vmm_lock with IRQs off can still make
 * progress and ACK the IPI.
 */
static void invalidate_page(uint64_t virtual_address)
{
    __asm__ __volatile__(
        "invlpg (%0)"
        :
        : "r"(virtual_address)
        : "memory"
    );
}


/*
 * ============================================================
 * Address validation
 * ============================================================
 */

int is_canonical_address(uint64_t address)
{
    uint64_t upper = address >> 48;

    /*
     * x86-64 canonical addresses:
     *
     * bits 63:48 must be either:
     *
     * 0000...
     *
     * or
     *
     * FFFF...
     */

    if (upper == 0x0000ULL)
        return 1;

    if (upper == 0xFFFFULL)
        return 1;

    return 0;
}


static int is_valid_physical_address(uint64_t address)
{
    /*
     * Physical pages must be 4 KiB aligned.
     */

    if (address & (VMM_PAGE_SIZE_4K - 1ULL))
        return 0;

    /*
     * Current physical-address support is limited
     * by the VMM physical address mask.
     */

    if (address > VMM_PAGE_ADDRESS_MASK)
        return 0;

    return 1;
}


/*
 * ============================================================
 * Address-space ownership
 * ============================================================
 */

static int is_kernel_address_space(uint64_t pml4_physical)
{
    if (pml4_physical == 0)
        return 0;

    return pml4_physical == kernel_pml4_physical;
}


/*
 * ============================================================
 * Physical -> virtual helpers
 * ============================================================
 */

void *vmm_phys_to_virt(uint64_t physical_address)
{
    if (!direct_map_ready)
        return 0;

    if (physical_address >= VMM_DIRECT_MAP_SIZE)
        return 0;

    return (void *)(VMM_DIRECT_MAP_BASE + physical_address);
}


uint64_t vmm_virt_to_phys_direct(uint64_t virtual_address)
{
    if (virtual_address < VMM_DIRECT_MAP_BASE)
        return 0;

    if (virtual_address >=
        VMM_DIRECT_MAP_BASE + VMM_DIRECT_MAP_SIZE)
    {
        return 0;
    }

    return virtual_address - VMM_DIRECT_MAP_BASE;
}


/*
 * ============================================================
 * Page-table physical access
 * ============================================================
 */

static uint64_t *pml4_from_physical(uint64_t physical_address)
{
    if (!is_valid_physical_address(physical_address))
        return 0;

    return (uint64_t *)vmm_phys_to_virt(physical_address);
}


/*
 * ============================================================
 * Page-table allocation
 * ============================================================
 */

static uint64_t allocate_table(void)
{
    uint64_t physical = pmm_alloc_page();

    if (physical == 0)
        return 0;

    uint64_t *table =
        (uint64_t *)vmm_phys_to_virt(physical);

    if (table == 0)
    {
        pmm_free_page(physical);
        return 0;
    }

    for (uint64_t i = 0;
         i < VMM_TABLE_ENTRIES;
         i++)
    {
        table[i] = 0;
    }

    owned_table_count++;

    return physical;
}


/*
 * ============================================================
 * Page-table release
 * ============================================================
 */

static int release_table(uint64_t physical_address)
{
    if (physical_address == 0)
        return -1;

    if (pmm_free_page(physical_address) != 0)
        return -1;

    if (owned_table_count > 0)
        owned_table_count--;

    return 0;
}


/*
 * ============================================================
 * Get/create page-table hierarchy
 * ============================================================
 */

static uint64_t *get_page_entry_from_pml4(
    uint64_t *root_pml4,
    uint64_t virtual_address,
    int create
)
{
    if (root_pml4 == 0)
        return 0;

    uint64_t pml4_index =
        (virtual_address >> 39) & 0x1FFULL;

    uint64_t pdpt_index =
        (virtual_address >> 30) & 0x1FFULL;

    uint64_t pd_index =
        (virtual_address >> 21) & 0x1FFULL;

    uint64_t pt_index =
        (virtual_address >> 12) & 0x1FFULL;


    /*
     * ========================================================
     * PML4 -> PDPT
     * ========================================================
     */

    uint64_t pml4_entry =
        root_pml4[pml4_index];

    uint64_t pdpt_physical;


    if ((pml4_entry & VMM_PAGE_PRESENT) == 0)
    {
        if (!create)
            return 0;

        pdpt_physical = allocate_table();

        if (pdpt_physical == 0)
            return 0;

        pml4_entry =
            pdpt_physical |
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE;

        /*
         * User bit is propagated for lower-half
         * address spaces.
         */

        if ((virtual_address >> 47) == 0)
        {
            pml4_entry |= VMM_PAGE_USER;
        }

        root_pml4[pml4_index] =
            pml4_entry;
    }
    else
    {
        pdpt_physical =
            pml4_entry &
            VMM_PAGE_ADDRESS_MASK;
    }


    uint64_t *pdpt =
        (uint64_t *)vmm_phys_to_virt(
            pdpt_physical
        );

    if (pdpt == 0)
        return 0;


    /*
     * ========================================================
     * PDPT -> PD
     * ========================================================
     */

    uint64_t pdpt_entry =
        pdpt[pdpt_index];

    uint64_t pd_physical;


    if ((pdpt_entry & VMM_PAGE_PRESENT) == 0)
    {
        if (!create)
            return 0;

        /*
         * Cannot create a PT below a 1 GiB page.
         */

        if (pdpt_entry & VMM_PAGE_LARGE)
            return 0;

        pd_physical = allocate_table();

        if (pd_physical == 0)
            return 0;

        pdpt_entry =
            pd_physical |
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE;

        if ((virtual_address >> 47) == 0)
        {
            pdpt_entry |= VMM_PAGE_USER;
        }

        pdpt[pdpt_index] =
            pdpt_entry;
    }
    else
    {
        if (pdpt_entry & VMM_PAGE_LARGE)
            return 0;

        pd_physical =
            pdpt_entry &
            VMM_PAGE_ADDRESS_MASK;
    }


    uint64_t *pd =
        (uint64_t *)vmm_phys_to_virt(
            pd_physical
        );

    if (pd == 0)
        return 0;


    /*
     * ========================================================
     * PD -> PT
     * ========================================================
     */

    uint64_t pd_entry =
        pd[pd_index];

    uint64_t pt_physical;


    if ((pd_entry & VMM_PAGE_PRESENT) == 0)
    {
        if (!create)
            return 0;

        /*
         * Cannot create a PT below a 2 MiB page.
         */

        if (pd_entry & VMM_PAGE_LARGE)
            return 0;

        pt_physical = allocate_table();

        if (pt_physical == 0)
            return 0;

        pd_entry =
            pt_physical |
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE;

        if ((virtual_address >> 47) == 0)
        {
            pd_entry |= VMM_PAGE_USER;
        }

        pd[pd_index] =
            pd_entry;
    }
    else
    {
        if (pd_entry & VMM_PAGE_LARGE)
            return 0;

        pt_physical =
            pd_entry &
            VMM_PAGE_ADDRESS_MASK;
    }


    uint64_t *pt =
        (uint64_t *)vmm_phys_to_virt(
            pt_physical
        );

    if (pt == 0)
        return 0;


    return &pt[pt_index];
}


/*
 * ============================================================
 * Table cleanup helpers
 * ============================================================
 */

static int table_is_empty(uint64_t *table)
{
    if (table == 0)
        return 1;

    for (uint64_t i = 0;
         i < VMM_TABLE_ENTRIES;
         i++)
    {
        if (table[i] & VMM_PAGE_PRESENT)
            return 0;
    }

    return 1;
}


/*
 * ============================================================
 * Map page in explicit address space
 * ============================================================
 */

static int vmm_map_page_in_space_unlocked(
    uint64_t pml4_physical,
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
)
{
    if (pml4_physical == 0)
        return -1;

    if (!is_canonical_address(virtual_address))
        return -1;

    if (!is_valid_physical_address(physical_address))
        return -1;

    if (virtual_address &
        (VMM_PAGE_SIZE_4K - 1ULL))
    {
        return -1;
    }

    if (physical_address &
        (VMM_PAGE_SIZE_4K - 1ULL))
    {
        return -1;
    }

    if (!direct_map_ready)
        return -1;


    /*
     * ========================================================
     * Direct Map protection
     * ========================================================
     */

    if (virtual_address >= VMM_DIRECT_MAP_BASE &&
        virtual_address <
        VMM_DIRECT_MAP_BASE + VMM_DIRECT_MAP_SIZE)
    {
        return -1;
    }


    /*
     * ========================================================
     * Higher-half protection
     * ========================================================
     */

    if ((virtual_address >> 47) & 1ULL)
    {
        if (!is_kernel_address_space(pml4_physical))
            return -1;
    }


    uint64_t *root_pml4 =
        pml4_from_physical(pml4_physical);

    if (root_pml4 == 0)
        return -1;


    uint64_t *page_entry =
        get_page_entry_from_pml4(
            root_pml4,
            virtual_address,
            1
        );

    if (page_entry == 0)
        return -1;


    /*
     * Never overwrite an existing mapping.
     */

    if (*page_entry & VMM_PAGE_PRESENT)
        return -1;


    /*
     * Install mapping.
     */

    *page_entry =
        (physical_address &
         VMM_PAGE_ADDRESS_MASK) |
        (flags & ~VMM_PAGE_LARGE) |
        VMM_PAGE_PRESENT;


    /*
     * Target address space may not be active.
     *
     * Therefore no INVLPG here.
     */

    return 0;
}



int vmm_map_page_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
)
{
    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    int result =
        vmm_map_page_in_space_unlocked(
            pml4_physical,
            virtual_address,
            physical_address,
            flags
        );

    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return result;
}


/*
 * ============================================================
 * Map page in current address space
 * ============================================================
 */

int vmm_map_page(
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
)
{
    uint64_t current_pml4 =
        get_current_cr3();

    if (current_pml4 == 0)
        return -1;

    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    int result =
        vmm_map_page_in_space_unlocked(
            current_pml4,
            virtual_address,
            physical_address,
            flags
        );

    if (result == 0)
    {
        invalidate_page(virtual_address);
    }

    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return result;
}


/*
 * ============================================================
 * Unmap page in explicit address space
 * ============================================================
 */

static int vmm_unmap_page_in_space_unlocked(
    uint64_t pml4_physical,
    uint64_t virtual_address
)
{
    if (pml4_physical == 0)
        return -1;

    if (!is_canonical_address(virtual_address))
        return -1;

    if (virtual_address &
        (VMM_PAGE_SIZE_4K - 1ULL))
    {
        return -1;
    }

    if (!direct_map_ready)
        return -1;


    /*
     * Never modify Direct Map.
     */

    if (virtual_address >= VMM_DIRECT_MAP_BASE &&
        virtual_address <
        VMM_DIRECT_MAP_BASE + VMM_DIRECT_MAP_SIZE)
    {
        return -1;
    }


    /*
     * Higher-half may only be modified
     * from the kernel address space.
     */

    if ((virtual_address >> 47) & 1ULL)
    {
        if (!is_kernel_address_space(pml4_physical))
            return -1;
    }


    uint64_t *root_pml4 =
        pml4_from_physical(pml4_physical);

    if (root_pml4 == 0)
        return -1;


    uint64_t pml4_index =
        (virtual_address >> 39) & 0x1FFULL;

    uint64_t pdpt_index =
        (virtual_address >> 30) & 0x1FFULL;

    uint64_t pd_index =
        (virtual_address >> 21) & 0x1FFULL;

    uint64_t pt_index =
        (virtual_address >> 12) & 0x1FFULL;


    /*
     * ========================================================
     * PML4
     * ========================================================
     */

    uint64_t pml4_entry =
        root_pml4[pml4_index];

    if (!(pml4_entry & VMM_PAGE_PRESENT))
        return -1;


    uint64_t pdpt_physical =
        pml4_entry &
        VMM_PAGE_ADDRESS_MASK;

    uint64_t *pdpt =
        (uint64_t *)vmm_phys_to_virt(
            pdpt_physical
        );

    if (pdpt == 0)
        return -1;


    /*
     * ========================================================
     * PDPT
     * ========================================================
     */

    uint64_t pdpt_entry =
        pdpt[pdpt_index];

    if (!(pdpt_entry & VMM_PAGE_PRESENT))
        return -1;


    /*
     * Do not unmap part of a 1 GiB page.
     */

    if (pdpt_entry & VMM_PAGE_LARGE)
        return -1;


    uint64_t pd_physical =
        pdpt_entry &
        VMM_PAGE_ADDRESS_MASK;

    uint64_t *pd =
        (uint64_t *)vmm_phys_to_virt(
            pd_physical
        );

    if (pd == 0)
        return -1;


    /*
     * ========================================================
     * PD
     * ========================================================
     */

    uint64_t pd_entry =
        pd[pd_index];

    if (!(pd_entry & VMM_PAGE_PRESENT))
        return -1;


    /*
     * Do not unmap part of a 2 MiB page.
     */

    if (pd_entry & VMM_PAGE_LARGE)
        return -1;


    uint64_t pt_physical =
        pd_entry &
        VMM_PAGE_ADDRESS_MASK;

    uint64_t *pt =
        (uint64_t *)vmm_phys_to_virt(
            pt_physical
        );

    if (pt == 0)
        return -1;


    /*
     * ========================================================
     * PT
     * ========================================================
     */

    uint64_t page_entry =
        pt[pt_index];

    if (!(page_entry & VMM_PAGE_PRESENT))
        return -1;


    /*
     * Clear PTE.
     */

    pt[pt_index] = 0;


    /*
     * ========================================================
     * PT cleanup
     * ========================================================
     */

    if (table_is_empty(pt))
    {
        pd[pd_index] = 0;

        if (release_table(pt_physical) != 0)
            return -1;
    }


    /*
     * ========================================================
     * PD cleanup
     * ========================================================
     */

    if (table_is_empty(pd))
    {
        pdpt[pdpt_index] = 0;

        if (release_table(pd_physical) != 0)
            return -1;
    }


    /*
     * ========================================================
     * PDPT cleanup
     * ========================================================
     */

    if (table_is_empty(pdpt))
    {
        root_pml4[pml4_index] = 0;

        if (release_table(pdpt_physical) != 0)
            return -1;
    }


    /*
     * TLB invalidation is performed by the locked wrappers
     * via tlb_shootdown_page() after vmm_lock is released
     * (5fa6a55 residual closed).
     */

    return 0;
}



int vmm_unmap_page_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address
)
{
    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    int result =
        vmm_unmap_page_in_space_unlocked(
            pml4_physical,
            virtual_address
        );

    spin_unlock_irqrestore(&vmm_lock, irq_flags);

    /*
     * Shootdown after vmm_lock release (5fa6a55).
     */
    if (result == 0)
    {
        tlb_shootdown_page(
            virtual_address
        );
    }

    return result;
}


/*
 * ============================================================
 * Unmap current address space
 * ============================================================
 */

int vmm_unmap_page(uint64_t virtual_address)
{
    uint64_t current_pml4 =
        get_current_cr3();

    if (current_pml4 == 0)
        return -1;

    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    int result =
        vmm_unmap_page_in_space_unlocked(
            current_pml4,
            virtual_address
        );

    spin_unlock_irqrestore(&vmm_lock, irq_flags);

    if (result == 0)
    {
        tlb_shootdown_page(
            virtual_address
        );
    }

    return result;
}


/*
 * ============================================================
 * Kernel-global mappings
 * ============================================================
 */

int vmm_map_kernel_page(
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
)
{
    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    int result =
        vmm_map_page_in_space_unlocked(
            kernel_pml4_physical,
            virtual_address,
            physical_address,
            flags
        );

    /*
     * Shared higher-half: this CPU may be on a process CR3 that
     * still walks the same kernel PTEs. Always invlpg locally.
     * New present mappings do not require remote shootdown;
     * absence of a TLB entry causes a walk that sees the PTE.
     */
    if (result == 0)
    {
        invalidate_page(
            virtual_address
        );
    }

    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return result;
}


int vmm_unmap_kernel_page(
    uint64_t virtual_address
)
{
    if (!is_canonical_address(virtual_address))
        return -1;

    if (virtual_address &
        (VMM_PAGE_SIZE_4K - 1ULL))
    {
        return -1;
    }

    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    uint64_t *page_entry =
        get_page_entry_from_pml4(
            pml4,
            virtual_address,
            0
        );

    if (page_entry == 0 ||
        !(*page_entry & VMM_PAGE_PRESENT))
    {
        spin_unlock_irqrestore(&vmm_lock, irq_flags);
        return -1;
    }

    /*
     * Keep the shared page-table subtree allocated.  Process
     * PML4 entries may already reference it.
     */
    *page_entry = 0;

    spin_unlock_irqrestore(&vmm_lock, irq_flags);

    /*
     * Shared higher-half: INVLPG on every online CPU before
     * the caller may free/reuse the backing frame.
     *
     * Closes the 5fa6a55 residual (was local-only invlpg).
     */
    tlb_shootdown_page(
        virtual_address
    );

    return 0;
}


int vmm_share_kernel_mapping(
    uint64_t pml4_physical,
    uint64_t virtual_address
)
{
    if (!is_canonical_address(virtual_address))
        return -1;

    if (((virtual_address >> 47) & 1ULL) == 0)
        return -1;

    if (pml4_physical == 0)
        return -1;

    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    uint64_t pml4_index =
        (virtual_address >> 39) & 0x1FFULL;

    uint64_t kernel_entry =
        pml4[pml4_index];

    if (!(kernel_entry & VMM_PAGE_PRESENT))
    {
        spin_unlock_irqrestore(&vmm_lock, irq_flags);
        return -1;
    }

    uint64_t *target_pml4 =
        pml4_from_physical(
            pml4_physical
        );

    if (target_pml4 == 0)
    {
        spin_unlock_irqrestore(&vmm_lock, irq_flags);
        return -1;
    }

    uint64_t target_entry =
        target_pml4[pml4_index];

    uint64_t software_mask =
        ~(VMM_PAGE_ACCESSED |
          VMM_PAGE_DIRTY);

    if ((target_entry & VMM_PAGE_PRESENT) &&
        (target_entry & software_mask) !=
        (kernel_entry & software_mask))
    {
        spin_unlock_irqrestore(&vmm_lock, irq_flags);
        return -1;
    }

    target_pml4[pml4_index] =
        kernel_entry;

    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return 0;
}


/*
 * ============================================================
 * Copy kernel higher-half into a process PML4
 * ============================================================
 *
 * Higher-half PML4 slots are shared pointers into kernel
 * page-table trees. Copy them atomically under vmm_lock so a
 * concurrent vmm_map_kernel_page / direct-map install cannot
 * race with address_space_create.
 *
 * ============================================================
 */

int vmm_copy_kernel_higher_half(
    uint64_t dest_pml4_physical
)
{
    if (dest_pml4_physical == 0)
        return -1;

    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    if (pml4 == 0 || kernel_pml4_physical == 0)
    {
        spin_unlock_irqrestore(&vmm_lock, irq_flags);
        return -1;
    }

    uint64_t *dest_pml4 =
        pml4_from_physical(
            dest_pml4_physical
        );

    if (dest_pml4 == 0)
    {
        spin_unlock_irqrestore(&vmm_lock, irq_flags);
        return -1;
    }

    for (uint64_t index = 256;
         index < VMM_TABLE_ENTRIES;
         index++)
    {
        dest_pml4[index] =
            pml4[index];
    }

    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return 0;
}


/*
 * ============================================================
 * Virtual -> Physical
 * ============================================================
 */

static uint64_t vmm_virt_to_phys_in_space_unlocked(
    uint64_t pml4_physical,
    uint64_t virtual_address
)
{
    if (pml4_physical == 0)
        return 0;

    if (!is_canonical_address(virtual_address))
        return 0;


    /*
     * Direct Map shortcut.
     */

    if (virtual_address >= VMM_DIRECT_MAP_BASE &&
        virtual_address <
        VMM_DIRECT_MAP_BASE + VMM_DIRECT_MAP_SIZE)
    {
        return vmm_virt_to_phys_direct(
            virtual_address
        );
    }


    uint64_t *root_pml4 =
        pml4_from_physical(pml4_physical);

    if (root_pml4 == 0)
        return 0;


    /*
     * ========================================================
     * PML4
     * ========================================================
     */

    uint64_t pml4_entry =
        root_pml4[
            (virtual_address >> 39) & 0x1FFULL
        ];

    if (!(pml4_entry & VMM_PAGE_PRESENT))
        return 0;


    uint64_t *pdpt =
        (uint64_t *)vmm_phys_to_virt(
            pml4_entry &
            VMM_PAGE_ADDRESS_MASK
        );

    if (pdpt == 0)
        return 0;


    /*
     * ========================================================
     * PDPT
     * ========================================================
     */

    uint64_t pdpt_entry =
        pdpt[
            (virtual_address >> 30) & 0x1FFULL
        ];

    if (!(pdpt_entry & VMM_PAGE_PRESENT))
        return 0;


    /*
     * ========================================================
     * 1 GiB page
     * ========================================================
     */

    if (pdpt_entry & VMM_PAGE_LARGE)
    {
        return
            (pdpt_entry &
             VMM_PAGE_ADDRESS_MASK) +
            (virtual_address &
             (VMM_PAGE_SIZE_1G - 1ULL));
    }


    uint64_t *pd =
        (uint64_t *)vmm_phys_to_virt(
            pdpt_entry &
            VMM_PAGE_ADDRESS_MASK
        );

    if (pd == 0)
        return 0;


    /*
     * ========================================================
     * PD
     * ========================================================
     */

    uint64_t pd_entry =
        pd[
            (virtual_address >> 21) & 0x1FFULL
        ];

    if (!(pd_entry & VMM_PAGE_PRESENT))
        return 0;


    /*
     * ========================================================
     * 2 MiB page
     * ========================================================
     */

    if (pd_entry & VMM_PAGE_LARGE)
    {
        return
            (pd_entry &
             VMM_PAGE_ADDRESS_MASK) +
            (virtual_address &
             (VMM_PAGE_SIZE_2M - 1ULL));
    }


    uint64_t *pt =
        (uint64_t *)vmm_phys_to_virt(
            pd_entry &
            VMM_PAGE_ADDRESS_MASK
        );

    if (pt == 0)
        return 0;


    /*
     * ========================================================
     * PT
     * ========================================================
     */

    uint64_t page_entry =
        pt[
            (virtual_address >> 12) & 0x1FFULL
        ];

    if (!(page_entry & VMM_PAGE_PRESENT))
        return 0;


    return
        (page_entry &
         VMM_PAGE_ADDRESS_MASK) +
        (virtual_address &
         (VMM_PAGE_SIZE_4K - 1ULL));
}
uint64_t vmm_virt_to_phys_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address
)
{
    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    uint64_t result =
        vmm_virt_to_phys_in_space_unlocked(
            pml4_physical,
            virtual_address
        );

    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return result;
}



/*
 * ============================================================
 * Virtual -> Physical current address space
 * ============================================================
 */

uint64_t vmm_virt_to_phys(
    uint64_t virtual_address
)
{
    return
        vmm_virt_to_phys_in_space(
            get_current_cr3(),
            virtual_address
        );
}


/*
 * ============================================================
 * Get page flags in explicit address space
 * ============================================================
 *
 * Used by the user-space manager to verify:
 *
 *     PRESENT
 *     WRITABLE
 *     USER
 *     NX
 *
 * for a virtual page.
 *
 * Returns 0 when the page is not mapped.
 *
 * ============================================================
 */

static uint64_t vmm_get_page_flags_in_space_unlocked(
    uint64_t pml4_physical,
    uint64_t virtual_address
)
{
    if (pml4_physical == 0)
        return 0;

    if (!is_canonical_address(virtual_address))
        return 0;

    /*
     * ========================================================
     * PML4
     * ========================================================
     */

    uint64_t *root_pml4 =
        pml4_from_physical(pml4_physical);

    if (root_pml4 == 0)
        return 0;


    uint64_t pml4_entry =
        root_pml4[
            (virtual_address >> 39) & 0x1FFULL
        ];

    if (!(pml4_entry & VMM_PAGE_PRESENT))
        return 0;


    /*
     * ========================================================
     * PDPT
     * ========================================================
     */

    uint64_t *pdpt =
        (uint64_t *)vmm_phys_to_virt(
            pml4_entry &
            VMM_PAGE_ADDRESS_MASK
        );

    if (pdpt == 0)
        return 0;


    uint64_t pdpt_entry =
        pdpt[
            (virtual_address >> 30) & 0x1FFULL
        ];

    if (!(pdpt_entry & VMM_PAGE_PRESENT))
        return 0;


    /*
     * ========================================================
     * 1 GiB page
     * ========================================================
     */

    if (pdpt_entry & VMM_PAGE_LARGE)
    {
        return pdpt_entry &
            (
                VMM_PAGE_PRESENT |
                VMM_PAGE_WRITABLE |
                VMM_PAGE_USER |
                VMM_PAGE_LARGE |
                VMM_PAGE_NX
            );
    }


    /*
     * ========================================================
     * PD
     * ========================================================
     */

    uint64_t *pd =
        (uint64_t *)vmm_phys_to_virt(
            pdpt_entry &
            VMM_PAGE_ADDRESS_MASK
        );

    if (pd == 0)
        return 0;


    uint64_t pd_entry =
        pd[
            (virtual_address >> 21) & 0x1FFULL
        ];

    if (!(pd_entry & VMM_PAGE_PRESENT))
        return 0;


    /*
     * ========================================================
     * 2 MiB page
     * ========================================================
     */

    if (pd_entry & VMM_PAGE_LARGE)
    {
        return pd_entry &
            (
                VMM_PAGE_PRESENT |
                VMM_PAGE_WRITABLE |
                VMM_PAGE_USER |
                VMM_PAGE_LARGE |
                VMM_PAGE_NX
            );
    }


    /*
     * ========================================================
     * PT
     * ========================================================
     */

    uint64_t *pt =
        (uint64_t *)vmm_phys_to_virt(
            pd_entry &
            VMM_PAGE_ADDRESS_MASK
        );

    if (pt == 0)
        return 0;


    uint64_t page_entry =
        pt[
            (virtual_address >> 12) & 0x1FFULL
        ];

    if (!(page_entry & VMM_PAGE_PRESENT))
        return 0;


    return page_entry &
        (
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE |
            VMM_PAGE_USER |
            VMM_PAGE_NX
        );
}
uint64_t vmm_get_page_flags_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address
)
{
    uint64_t irq_flags =
        spin_lock_irqsave(&vmm_lock);

    uint64_t result =
        vmm_get_page_flags_in_space_unlocked(
            pml4_physical,
            virtual_address
        );

    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return result;
}



/*
 * ============================================================
 * VMM mapping self-test
 * ============================================================
 */

static int vmm_mapping_self_test(void)
{
    const uint64_t test_virtual =
        0x0000000100000000ULL;

    uint64_t baseline =
        pmm_used_page_count();

    serial_write_string(
        "VMM: mapping self-test\n"
    );


    /*
     * Allocate physical frame.
     */

    uint64_t test_physical =
        pmm_alloc_page();

    if (test_physical == 0)
    {
        serial_write_string(
            "VMM: test allocation FAILED\n"
        );

        return -1;
    }


    /*
     * Map.
     */

    if (vmm_map_page(
            test_virtual,
            test_physical,
            VMM_PAGE_WRITABLE
        ) != 0)
    {
        serial_write_string(
            "VMM: test map FAILED\n"
        );

        pmm_free_page(test_physical);

        return -1;
    }


    /*
     * Access memory.
     */

    volatile uint64_t *memory =
        (volatile uint64_t *)test_virtual;

    const uint64_t pattern =
        0xCAFEBABEDEADBEEFULL;

    *memory = pattern;

    if (*memory != pattern)
    {
        serial_write_string(
            "VMM: test memory access FAILED\n"
        );

        vmm_unmap_page(test_virtual);

        pmm_free_page(test_physical);

        return -1;
    }


    /*
     * Translation.
     */

    uint64_t translated =
        vmm_virt_to_phys(test_virtual);

    if (translated != test_physical)
    {
        serial_write_string(
            "VMM: test translation FAILED\n"
        );

        vmm_unmap_page(test_virtual);

        pmm_free_page(test_physical);

        return -1;
    }


    /*
     * Unmap.
     */

    if (vmm_unmap_page(test_virtual) != 0)
    {
        serial_write_string(
            "VMM: test unmap FAILED\n"
        );

        pmm_free_page(test_physical);

        return -1;
    }


    /*
     * Mapping must disappear.
     */

    if (vmm_virt_to_phys(test_virtual) != 0)
    {
        serial_write_string(
            "VMM: stale mapping FAILED\n"
        );

        pmm_free_page(test_physical);

        return -1;
    }


    /*
     * Free physical frame.
     */

    if (pmm_free_page(test_physical) != 0)
    {
        serial_write_string(
            "VMM: test frame free FAILED\n"
        );

        return -1;
    }


    /*
     * Verify allocation accounting.
     */

    uint64_t after_cleanup =
        pmm_used_page_count();

    if (after_cleanup != baseline)
    {
        serial_write_string(
            "VMM: cleanup accounting FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "VMM: mapping self-test OK\n"
    );

    return 0;
}


/*
 * ============================================================
 * Direct Map construction
 * ============================================================
 *
 * Builds a 4 GiB direct physical map at:
 *
 *     VMM_DIRECT_MAP_BASE + physical
 *
 * using 2 MiB pages.
 *
 * ============================================================
 */

static int vmm_create_direct_map(void)
{
    const uint64_t pml4_index =
        (VMM_DIRECT_MAP_BASE >> 39) & 0x1FFULL;

    const uint64_t pdpt_entries_needed = 4ULL;


    uint64_t pdpt_physical =
        pmm_alloc_page();

    if (pdpt_physical == 0)
        return -1;


    uint64_t *pdpt =
        (uint64_t *)pdpt_physical;

    for (uint64_t i = 0;
         i < VMM_TABLE_ENTRIES;
         i++)
    {
        pdpt[i] = 0;
    }


    uint64_t pd_physical[4] =
        {0, 0, 0, 0};


    for (uint64_t i = 0;
         i < pdpt_entries_needed;
         i++)
    {
        pd_physical[i] =
            pmm_alloc_page();

        if (pd_physical[i] == 0)
        {
            for (uint64_t j = 0; j < i; j++)
            {
                if (pd_physical[j] != 0)
                {
                    pmm_free_page(
                        pd_physical[j]
                    );
                }
            }

            pmm_free_page(pdpt_physical);

            return -1;
        }


        uint64_t *pd =
            (uint64_t *)pd_physical[i];


        for (uint64_t j = 0;
             j < VMM_TABLE_ENTRIES;
             j++)
        {
            uint64_t physical =
                (i * VMM_PAGE_SIZE_1G) +
                (j * VMM_PAGE_SIZE_2M);

            pd[j] =
                physical |
                VMM_PAGE_PRESENT |
                VMM_PAGE_WRITABLE |
                VMM_PAGE_LARGE;
        }


        pdpt[i] =
            pd_physical[i] |
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE;
    }


    uint64_t *kernel_pml4 =
        (uint64_t *)kernel_pml4_physical;

    if (kernel_pml4 == 0)
    {
        for (uint64_t i = 0;
             i < pdpt_entries_needed;
             i++)
        {
            if (pd_physical[i] != 0)
                pmm_free_page(pd_physical[i]);
        }

        pmm_free_page(pdpt_physical);

        return -1;
    }


    if (kernel_pml4[pml4_index] &
        VMM_PAGE_PRESENT)
    {
        for (uint64_t i = 0;
             i < pdpt_entries_needed;
             i++)
        {
            if (pd_physical[i] != 0)
                pmm_free_page(pd_physical[i]);
        }

        pmm_free_page(pdpt_physical);

        return -1;
    }


    kernel_pml4[pml4_index] =
        pdpt_physical |
        VMM_PAGE_PRESENT |
        VMM_PAGE_WRITABLE;


    owned_table_count +=
        1ULL + pdpt_entries_needed;

    direct_map_ready = 1;

    return 0;
}


/*
 * ============================================================
 * VMM initialization
 * ============================================================
 */

int vmm_init(void)
{
    /*
     * Bootstrap PML4.
     */

    uint64_t pml4_physical =
        get_current_cr3();


    /*
     * Remember the kernel PML4.
     */

    kernel_pml4_physical =
        pml4_physical;


    /*
     * Initially access it through
     * its identity/bootstrap mapping.
     */

    pml4 =
        (uint64_t *)pml4_physical;

    direct_map_ready = 0;
    owned_table_count = 0;


    /*
     * ========================================================
     * Build Direct Map
     * ========================================================
     */

    if (vmm_create_direct_map() != 0)
    {
        serial_write_string(
            "VMM: direct map creation FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "VMM: direct map ready\n"
    );


    /*
     * Access PML4 through Direct Map.
     */

    pml4 =
        (uint64_t *)vmm_phys_to_virt(
            pml4_physical
        );

    if (pml4 == 0)
    {
        serial_write_string(
            "VMM: PML4 conversion FAILED\n"
        );

        direct_map_ready = 0;

        return -1;
    }


    /*
     * ========================================================
     * Direct Map self-test
     * ========================================================
     */

    uint64_t test_physical =
        pmm_alloc_page();

    if (test_physical == 0)
    {
        serial_write_string(
            "VMM: direct map allocation FAILED\n"
        );

        return -1;
    }


    volatile uint64_t *test_virtual =
        (volatile uint64_t *)
        vmm_phys_to_virt(
            test_physical
        );

    if (test_virtual == 0)
    {
        serial_write_string(
            "VMM: direct map conversion FAILED\n"
        );

        pmm_free_page(test_physical);

        return -1;
    }


    uint64_t old_value =
        test_virtual[0];

    test_virtual[0] =
        0x123456789ABCDEF0ULL;


    if (test_virtual[0] !=
        0x123456789ABCDEF0ULL)
    {
        serial_write_string(
            "VMM: direct map memory test FAILED\n"
        );

        test_virtual[0] =
            old_value;

        pmm_free_page(test_physical);

        return -1;
    }


    test_virtual[0] =
        old_value;

    pmm_free_page(test_physical);


    serial_write_string(
        "VMM: direct map self-test OK\n"
    );


#if BITEOS_SELFTEST
    /*
     * ========================================================
     * Mapping self-test
     * ========================================================
     */

    if (vmm_mapping_self_test() != 0)
    {
        serial_write_string(
            "VMM: page mapping self-test FAILED\n"
        );

        return -1;
    }
#endif


    return 0;
}
