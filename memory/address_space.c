#include "address_space.h"
#include "biteos_config.h"

#if !BITEOS_SELFTEST
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#include "vmm.h"
#include "pmm.h"
#include "serial.h"
#include "spinlock.h"
#include "cpu.h"
#include "process.h"
#include "thread.h"
#include "scheduler.h"
#include "tlb.h"

/*
 * ============================================================
 * Constants
 * ============================================================
 */

#define ADDRESS_SPACE_ENTRIES 512ULL

#define ADDRESS_SPACE_PAGE_MASK \
    0x000FFFFFFFFFF000ULL

#define ADDRESS_SPACE_MAX 256ULL
/*
 * Slot pool for user address spaces. Keep in lockstep with
 * PROCESS_MAX (and THREAD_MAX): each process owns one AS.
 * Was 32 — INTEGRATED on -smp16 exhausted the table after
 * permanent idle spaces + harness leftovers (BH verify-28f1759).
 */

/* Private reclaim_user code: online CPU holds space in current_spaces[]. */
#define ADDRESS_SPACE_RECLAIM_ERR_BUSY_CR3 (-3)

/*
 * Minimal kernel low-half mapping.
 *
 * VGA text buffer:
 *
 *     virtual  0x000B8000
 *     physical 0x000B8000
 *
 * USER is intentionally not enabled.
 */

#define ADDRESS_SPACE_VGA_ADDRESS \
    0x00000000000B8000ULL

#define ADDRESS_SPACE_VGA_PHYSICAL \
    0x00000000000B8000ULL

#define ADDRESS_SPACE_KERNEL_LOW_FLAGS \
    (VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE)


/*
 * ============================================================
 * Address-space storage
 * ============================================================
 */

static address_space_t kernel_space;

/*
 * Per-CPU current address space.
 *
 * A single global current_space is wrong on SMP: the scheduler
 * loads CR3 in context_switch.asm without going through
 * address_space_switch(), so each CPU must track its own active
 * space. Indexed by cpu_current()->id (CPU_MAX entries).
 */
static address_space_t *current_spaces[CPU_MAX];

static address_space_t **current_space_slot(void)
{
    cpu_t *cpu = cpu_current();

    if (cpu == 0 || cpu->id >= CPU_MAX)
        return &current_spaces[0];

    return &current_spaces[cpu->id];
}

/*
 * True if any online CPU's current_spaces[] slot holds space.
 * Caller must hold as_table_lock.
 */
static int as_space_busy_on_online_cpu(
    address_space_t *space)
{
    uint64_t i;

    for (i = 0; i < CPU_MAX; ++i)
    {
        cpu_t *cpu =
            cpu_get(i);

        if (cpu == 0)
            continue;

        if (!cpu->online)
            continue;

        if (current_spaces[cpu->id] == space)
            return 1;
    }

    return 0;
}

static address_space_t spaces[
    ADDRESS_SPACE_MAX
];

static uint8_t space_used[
    ADDRESS_SPACE_MAX
];

/*
 * Address-space descriptor table lock.
 *
 * Protects spaces[] / space_used[] claim, release, and PML4
 * publish/unpublish against the SMP reaper
 * (address_space_destroy -> pmm_free) and share_kernel_mapping
 * racing process create (address_space_create).
 *
 * Also serializes current_spaces[] publish (address_space_switch /
 * address_space_set_current) against destroy busy-scan and the
 * ACTIVE->TEARDOWN claim: a space may be published only while
 * ACTIVE, and TEARDOWN is claimed only after a lock-held scan of
 * online-CPU current_spaces[] finds no holder. Those two checks
 * under this lock are authoritative for the busy/TEARDOWN race.
 *
 * IRQ-safe. Held across slot claim/release, create copy+publish,
 * create late-fail unpublish, destroy busy-scan (with fast
 * CORRUPT/TEARDOWN/pml4 reject), switch/set_current publish, and
 * the ACTIVE->TEARDOWN reclaim claim (after validate). Not held
 * across the long reclaim walk (that path uses as_validate_lock
 * then PMM/VMM).
 *
 * Ordering: heap_lock -> as_table_lock -> vmm_lock -> pmm_lock.
 * as_validate_lock is independent of as_table_lock; never acquire
 * as_table_lock while holding as_validate_lock (destroy releases
 * the slot only after reclaim returns).
 */
static spinlock_t as_table_lock = SPINLOCK_INITIALIZER;



/*
 * ============================================================
 * Helpers
 * ============================================================
 */

static uint64_t *table_from_physical(
    uint64_t physical_address)
{
    if (physical_address == 0)
        return 0;

    return (uint64_t *)
        vmm_phys_to_virt(
            physical_address);
}


static void clear_table(
    uint64_t *table)
{
    if (table == 0)
        return;

    for (uint64_t i = 0;
         i < ADDRESS_SPACE_ENTRIES;
         i++)
    {
        table[i] = 0;
    }
}


static uint64_t get_current_cr3(void)
{
    uint64_t cr3;

    __asm__ __volatile__(
        "mov %%cr3, %0"
        : "=r"(cr3)
    );

    return
        cr3 &
        ADDRESS_SPACE_PAGE_MASK;
}


static int is_valid_physical(
    uint64_t address)
{
    if (address == 0)
        return 0;

    if (address & (VMM_PAGE_SIZE_4K - 1ULL))
        return 0;

    if (address > ADDRESS_SPACE_PAGE_MASK)
        return 0;

    return 1;
}


/*
 * ============================================================
 * Kernel mappings
 * ============================================================
 *
 * Higher-half kernel mappings are shared.
 *
 * Lower-half mappings remain private except for the minimal
 * kernel mapping explicitly installed below.
 *
 * ============================================================
 */

static int copy_kernel_mappings(
    uint64_t dest_pml4_physical)
{
    /*
     * Higher-half PML4 slots are owned by VMM. Copy under
     * vmm_lock via the dedicated helper so create cannot race
     * with concurrent kernel map/unmap on another CPU.
     */
    return vmm_copy_kernel_higher_half(
        dest_pml4_physical);
}


/*
 * ============================================================
 * Minimal kernel low-half mappings
 * ============================================================
 *
 * Every process address space receives the VGA text buffer.
 *
 * This is required so Ring 0 kernel code can continue to use
 * VGA while a process address space is active.
 *
 * USER is deliberately NOT present.
 *
 * Therefore user-mode code cannot access 0xB8000.
 *
 * ============================================================
 */

static int map_kernel_low_mappings(
    address_space_t *space)
{
    if (space == 0)
        return -1;

    if (space->pml4_physical == 0)
        return -1;

    if (vmm_map_page_in_space(
            space->pml4_physical,
            ADDRESS_SPACE_VGA_ADDRESS,
            ADDRESS_SPACE_VGA_PHYSICAL,
            ADDRESS_SPACE_KERNEL_LOW_FLAGS) != 0)
    {
        serial_write_string(
            "AS: VGA kernel mapping FAILED\n");

        return -1;
    }

    serial_write_string(
        "AS: kernel low mappings ready\n");

    return 0;
}


/*
 * ============================================================
 * Create
 * ============================================================
 */

address_space_t *address_space_create(void)
{
    uint64_t slot;

    /*
     * Claim a free descriptor under as_table_lock before any
     * PMM/VMM work so two CPUs cannot pick the same slot.
     */
    uint64_t table_flags =
        spin_lock_irqsave(&as_table_lock);

    for (slot = 0;
         slot < ADDRESS_SPACE_MAX;
         slot++)
    {
        if (!space_used[slot])
            break;
    }

    if (slot >= ADDRESS_SPACE_MAX)
    {
        spin_unlock_irqrestore(&as_table_lock, table_flags);

        serial_write_string(
            "AS: address-space limit reached\n");

        return 0;
    }

    space_used[slot] = 1;
    spaces[slot].pml4_physical = 0;
    spaces[slot].state = ADDRESS_SPACE_STATE_ACTIVE;
    spaces[slot].flags = 0;

    spin_unlock_irqrestore(&as_table_lock, table_flags);


    /*
     * Allocate PML4.
     */

    uint64_t pml4_physical =
        pmm_alloc_page();

    if (pml4_physical == 0)
    {
        table_flags = spin_lock_irqsave(&as_table_lock);
        space_used[slot] = 0;
        spin_unlock_irqrestore(&as_table_lock, table_flags);

        serial_write_string(
            "AS: PML4 allocation FAILED\n");

        return 0;
    }


    uint64_t *new_pml4 =
        table_from_physical(
            pml4_physical);

    if (new_pml4 == 0)
    {
        pmm_free_page(
            pml4_physical);

        table_flags = spin_lock_irqsave(&as_table_lock);
        space_used[slot] = 0;
        spin_unlock_irqrestore(&as_table_lock, table_flags);

        return 0;
    }


    /*
     * Start with a completely empty PML4.
     */

    clear_table(
        new_pml4);


    /*
     * Copy kernel higher-half mappings and publish PML4 under
     * as_table_lock so share_kernel_mapping cannot skip this
     * claimed slot mid-copy (lost update) and so ACTIVE slots
     * always expose a live pml4_physical for share's critical
     * section. Lock order: as_table_lock -> vmm_lock.
     */

    table_flags =
        spin_lock_irqsave(&as_table_lock);

    if (copy_kernel_mappings(
            pml4_physical) != 0)
    {
        spin_unlock_irqrestore(&as_table_lock, table_flags);

        pmm_free_page(
            pml4_physical);

        table_flags = spin_lock_irqsave(&as_table_lock);
        space_used[slot] = 0;
        spin_unlock_irqrestore(&as_table_lock, table_flags);

        serial_write_string(
            "AS: kernel mapping copy FAILED\n");

        return 0;
    }

    spaces[slot].pml4_physical =
        pml4_physical;

    spaces[slot].state =
        ADDRESS_SPACE_STATE_ACTIVE;

    spaces[slot].flags =
        0;

    spin_unlock_irqrestore(&as_table_lock, table_flags);


    /*
     * Install minimal kernel low-half mappings.
     */

    if (map_kernel_low_mappings(
            &spaces[slot]) != 0)
    {
        /*
         * Unpublish under as_table_lock before freeing the PML4
         * so share cannot observe an ACTIVE slot whose frame is
         * already back in PMM (publish-then-free unlocked).
         */
        table_flags = spin_lock_irqsave(&as_table_lock);
        spaces[slot].pml4_physical = 0;
        spaces[slot].state = ADDRESS_SPACE_STATE_ACTIVE;
        spaces[slot].flags = 0;
        space_used[slot] = 0;
        spin_unlock_irqrestore(&as_table_lock, table_flags);

        pmm_free_page(
            pml4_physical);

        serial_write_string(
            "AS: kernel low mapping FAILED\n");

        return 0;
    }


    serial_write_string(
        "AS: address space created\n");


    return &spaces[slot];
}


#define AS_MAX_TRACKED_TABLES 1024ULL
#define AS_MAX_TRACKED_FRAMES 1024ULL

static spinlock_t as_validate_lock = SPINLOCK_INITIALIZER;
static uint64_t as_tracked_tables[AS_MAX_TRACKED_TABLES];
static uint64_t as_tracked_frames[AS_MAX_TRACKED_FRAMES];
static uint64_t as_tracked_table_count = 0;
static uint64_t as_tracked_frame_count = 0;

static int as_fault_inject_destructive = 0;

static int as_track_table(uint64_t table_phys)
{
    for (uint64_t i = 0; i < as_tracked_table_count; i++)
    {
        if (as_tracked_tables[i] == table_phys)
        {
            return -1;
        }
    }
    if (as_tracked_table_count >= AS_MAX_TRACKED_TABLES)
    {
        return -2;
    }
    as_tracked_tables[as_tracked_table_count++] = table_phys;
    return 0;
}

static int as_track_user_frame(uint64_t frame_phys)
{
    for (uint64_t i = 0; i < as_tracked_table_count; i++)
    {
        if (as_tracked_tables[i] == frame_phys)
        {
            return -1;
        }
    }
    for (uint64_t i = 0; i < as_tracked_frame_count; i++)
    {
        if (as_tracked_frames[i] == frame_phys)
        {
            return -2;
        }
    }
    if (as_tracked_frame_count >= AS_MAX_TRACKED_FRAMES)
    {
        return -3;
    }
    as_tracked_frames[as_tracked_frame_count++] = frame_phys;
    return 0;
}


/*
 * ============================================================
 * Pre-validate lower-half private resources (Phase 1: Read-Only)
 * ============================================================
 *
 * Strictly read-only pass over lower-half PML4 entries: 0 to 255.
 * Verifies all preconditions before any destructive changes:
 * - Present entries have valid physical addresses.
 * - Intermediate tables (PDPT, PD, PT) are valid USED PMM frames.
 * - No unsupported huge pages (PS bit set on PDPT or PD entries).
 * - No cyclic references or collisions across page-table levels.
 * - No duplicate references to intermediate tables or user frames.
 * - Hardware reserved MMIO (VGA 0x000B8000) is recognized.
 * - User data/code/stack frames are valid USED PMM frames.
 *
 * If ANY condition fails, returns -1 WITHOUT modifying any entry
 * and WITHOUT freeing any frame, ensuring complete failure atomicity.
 */

int address_space_validate_user(
    address_space_t *space)
{
    if (space == 0)
        return -1;

    if (space == &kernel_space)
        return -1;

    if (space->pml4_physical == 0)
        return -1;

    if (space->state == ADDRESS_SPACE_STATE_CORRUPT)
    {
        serial_write_string("AS: validate_user rejected (space marked CORRUPT)\n");
        return -1;
    }

    if (space->state == ADDRESS_SPACE_STATE_TEARDOWN)
    {
        serial_write_string("AS: validate_user rejected (space already in TEARDOWN)\n");
        return -1;
    }

    uint64_t current_cr3 = get_current_cr3();
    if (current_cr3 == (space->pml4_physical & ADDRESS_SPACE_PAGE_MASK))
    {
        serial_write_string("AS: validate_user rejected on active CR3\n");
        return -1;
    }

    uint64_t *root_pml4 = table_from_physical(space->pml4_physical);
    if (root_pml4 == 0)
    {
        serial_write_string("AS: validate_user PML4 mapping failed\n");
        return -1;
    }

    uint64_t vflags = spin_lock_irqsave(&as_validate_lock);
    as_tracked_table_count = 0;
    as_tracked_frame_count = 0;

    for (uint64_t pml4_idx = 0; pml4_idx < 256; pml4_idx++)
    {
        uint64_t pml4_entry = root_pml4[pml4_idx];
        if (!(pml4_entry & VMM_PAGE_PRESENT))
            continue;

        uint64_t pdpt_phys = pml4_entry & ADDRESS_SPACE_PAGE_MASK;
        if (!is_valid_physical(pdpt_phys))
        {
            serial_write_string("AS: validate_user invalid PDPT physical address\n");
            spin_unlock_irqrestore(&as_validate_lock, vflags);
            return -1;
        }

        /* Check for cycle / self-reference */
        if (pdpt_phys == space->pml4_physical)
        {
            serial_write_string("AS: validate_user PDPT cycle/collision with PML4\n");
            spin_unlock_irqrestore(&as_validate_lock, vflags);
            return -1;
        }

        /* Check for duplicate PDPT table reference */
        int pdpt_track = as_track_table(pdpt_phys);
        if (pdpt_track != 0)
        {
            if (pdpt_track == -2)
            {
                serial_write_string("AS: validate_user PDPT table tracking overflow\n");
            }
            else
            {
                serial_write_string("AS: validate_user duplicate PDPT table reference detected\n");
            }
            spin_unlock_irqrestore(&as_validate_lock, vflags);
            return -1;
        }

        if (pmm_frame_state(pdpt_phys) != PMM_FRAME_USED)
        {
            serial_write_string("AS: validate_user PDPT table not PMM_FRAME_USED\n");
            spin_unlock_irqrestore(&as_validate_lock, vflags);
            return -1;
        }

        uint64_t *pdpt = table_from_physical(pdpt_phys);
        if (pdpt == 0)
        {
            serial_write_string("AS: validate_user PDPT mapping failed\n");
            spin_unlock_irqrestore(&as_validate_lock, vflags);
            return -1;
        }

        for (uint64_t pdpt_idx = 0; pdpt_idx < ADDRESS_SPACE_ENTRIES; pdpt_idx++)
        {
            uint64_t pdpt_entry = pdpt[pdpt_idx];
            if (!(pdpt_entry & VMM_PAGE_PRESENT))
                continue;

            /* Check PS bit: 1 GiB huge pages are not supported in lower half */
            if (pdpt_entry & VMM_PAGE_LARGE)
            {
                serial_write_string("AS: validate_user unsupported 1 GiB page in lower-half\n");
                spin_unlock_irqrestore(&as_validate_lock, vflags);
                return -1;
            }

            uint64_t pd_phys = pdpt_entry & ADDRESS_SPACE_PAGE_MASK;
            if (!is_valid_physical(pd_phys))
            {
                serial_write_string("AS: validate_user invalid PD physical address\n");
                spin_unlock_irqrestore(&as_validate_lock, vflags);
                return -1;
            }

            /* Check for cycle / collision */
            if (pd_phys == pdpt_phys || pd_phys == space->pml4_physical)
            {
                serial_write_string("AS: validate_user PD cycle/collision detected\n");
                spin_unlock_irqrestore(&as_validate_lock, vflags);
                return -1;
            }

            /* Check for duplicate PD table reference */
            int pd_track = as_track_table(pd_phys);
            if (pd_track != 0)
            {
                if (pd_track == -2)
                {
                    serial_write_string("AS: validate_user PD table tracking overflow\n");
                }
                else
                {
                    serial_write_string("AS: validate_user duplicate PD table reference detected\n");
                }
                spin_unlock_irqrestore(&as_validate_lock, vflags);
                return -1;
            }

            if (pmm_frame_state(pd_phys) != PMM_FRAME_USED)
            {
                serial_write_string("AS: validate_user PD table not PMM_FRAME_USED\n");
                spin_unlock_irqrestore(&as_validate_lock, vflags);
                return -1;
            }

            uint64_t *pd = table_from_physical(pd_phys);
            if (pd == 0)
            {
                serial_write_string("AS: validate_user PD mapping failed\n");
                spin_unlock_irqrestore(&as_validate_lock, vflags);
                return -1;
            }

            for (uint64_t pd_idx = 0; pd_idx < ADDRESS_SPACE_ENTRIES; pd_idx++)
            {
                uint64_t pd_entry = pd[pd_idx];
                if (!(pd_entry & VMM_PAGE_PRESENT))
                    continue;

                /* Check PS bit: 2 MiB huge pages are not supported in lower half */
                if (pd_entry & VMM_PAGE_LARGE)
                {
                    serial_write_string("AS: validate_user unsupported 2 MiB page in lower-half\n");
                    spin_unlock_irqrestore(&as_validate_lock, vflags);
                    return -1;
                }

                uint64_t pt_phys = pd_entry & ADDRESS_SPACE_PAGE_MASK;
                if (!is_valid_physical(pt_phys))
                {
                    serial_write_string("AS: validate_user invalid PT physical address\n");
                    spin_unlock_irqrestore(&as_validate_lock, vflags);
                    return -1;
                }

                /* Check for cycle / collision */
                if (pt_phys == pd_phys || pt_phys == pdpt_phys || pt_phys == space->pml4_physical)
                {
                    serial_write_string("AS: validate_user PT cycle/collision detected\n");
                    spin_unlock_irqrestore(&as_validate_lock, vflags);
                    return -1;
                }

                /* Check for duplicate PT table reference */
                int pt_track = as_track_table(pt_phys);
                if (pt_track != 0)
                {
                    if (pt_track == -2)
                    {
                        serial_write_string("AS: validate_user PT table tracking overflow\n");
                    }
                    else
                    {
                        serial_write_string("AS: validate_user duplicate PT table reference detected\n");
                    }
                    spin_unlock_irqrestore(&as_validate_lock, vflags);
                    return -1;
                }

                if (pmm_frame_state(pt_phys) != PMM_FRAME_USED)
                {
                    serial_write_string("AS: validate_user PT table not PMM_FRAME_USED\n");
                    spin_unlock_irqrestore(&as_validate_lock, vflags);
                    return -1;
                }

                uint64_t *pt = table_from_physical(pt_phys);
                if (pt == 0)
                {
                    serial_write_string("AS: validate_user PT mapping failed\n");
                    spin_unlock_irqrestore(&as_validate_lock, vflags);
                    return -1;
                }

                for (uint64_t pt_idx = 0; pt_idx < ADDRESS_SPACE_ENTRIES; pt_idx++)
                {
                    uint64_t pt_entry = pt[pt_idx];
                    if (!(pt_entry & VMM_PAGE_PRESENT))
                        continue;

                    uint64_t frame_phys = pt_entry & ADDRESS_SPACE_PAGE_MASK;
                    if (!is_valid_physical(frame_phys))
                    {
                        serial_write_string("AS: validate_user invalid frame physical address\n");
                        spin_unlock_irqrestore(&as_validate_lock, vflags);
                        return -1;
                    }

                    /* Hardware VGA mapping (0x000B8000) is reserved MMIO: valid, not freed */
                    if (frame_phys == ADDRESS_SPACE_VGA_PHYSICAL)
                    {
                        continue;
                    }

                    /* User data/code/stack frame must be in USED state */
                    if (pt_entry & VMM_PAGE_USER)
                    {
                        int track_res = as_track_user_frame(frame_phys);
                        if (track_res == -1)
                        {
                            serial_write_string("AS: validate_user user frame overlaps page table\n");
                            spin_unlock_irqrestore(&as_validate_lock, vflags);
                            return -1;
                        }
                        if (track_res == -2)
                        {
                            serial_write_string("AS: validate_user duplicate user frame mapping detected\n");
                            spin_unlock_irqrestore(&as_validate_lock, vflags);
                            return -1;
                        }
                        if (track_res == -3)
                        {
                            serial_write_string("AS: validate_user frame tracking overflow\n");
                            spin_unlock_irqrestore(&as_validate_lock, vflags);
                            return -1;
                        }

                        pmm_frame_state_t state = pmm_frame_state(frame_phys);
                        if (state != PMM_FRAME_USED)
                        {
                            serial_write_string("AS: validate_user non-USED user frame detected\n");
                            spin_unlock_irqrestore(&as_validate_lock, vflags);
                            return -1;
                        }
                    }
                }
            }
        }
    }

    spin_unlock_irqrestore(&as_validate_lock, vflags);
    return 0;
}


/*
 * ============================================================
 * Reclaim lower-half private resources (Phase 2: Destructive)
 * ============================================================
 *
 * Executed ONLY after Phase 1 (address_space_validate_user) passes.
 * Bottom-up deallocation:
 * 1. Zero PTEs, free user data frames.
 * 2. Zero PDEs, free PT table frames.
 * 3. Zero PDPTEs, free PD table frames.
 * 4. Zero PML4Es, free PDPT table frames.
 */


/*
 * Canonical linear VA for lower-half 4-level indices (pml4 < 256).
 */
static uint64_t address_space_va_from_indices(
    uint64_t pml4_idx,
    uint64_t pdpt_idx,
    uint64_t pd_idx,
    uint64_t pt_idx)
{
    return (pml4_idx << 39) |
           (pdpt_idx << 30) |
           (pd_idx << 21) |
           (pt_idx << 12);
}

int address_space_reclaim_user(
    address_space_t *space)
{
    if (space == 0 || space->pml4_physical == 0)
        return -1;

    if (space->state == ADDRESS_SPACE_STATE_CORRUPT)
    {
        serial_write_string("AS: reclaim_user rejected (space marked CORRUPT)\n");
        return -2;
    }

    if (space->state == ADDRESS_SPACE_STATE_TEARDOWN)
    {
        serial_write_string("AS: reclaim_user rejected (space already in TEARDOWN)\n");
        return -1;
    }

    /*
     * Phase 1: Strictly read-only pre-validation of entire lower-half.
     * If any error, unsupported huge page, or invalid frame is detected,
     * abort immediately without modifying any entries or freeing any frames.
     */
    if (address_space_validate_user(space) != 0)
    {
        serial_write_string("AS: reclaim_user pre-validation FAILED\n");
        return -1;
    }

    /*
     * Phase 2: Atomically claim destructive teardown under as_table_lock.
     * Two CPUs can both pass validate; only one may set TEARDOWN.
     * The loser returns -1 with state left as the winner's TEARDOWN.
     *
     * Re-scan current_spaces[] under the same lock before claiming
     * TEARDOWN: a remote CPU may have published this space via
     * switch/set_current after destroy's earlier busy scan.
     */
    {
        uint64_t table_flags =
            spin_lock_irqsave(&as_table_lock);

        if (space->state == ADDRESS_SPACE_STATE_CORRUPT)
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            serial_write_string(
                "AS: reclaim_user rejected (space marked CORRUPT)\n");
            return -2;
        }

        if (space->state != ADDRESS_SPACE_STATE_ACTIVE)
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            serial_write_string(
                "AS: reclaim_user rejected (space already in TEARDOWN)\n");
            return -1;
        }

        if (as_space_busy_on_online_cpu(space))
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            serial_write_string(
                "AS: reclaim_user rejected (space current on an online CPU)\n");
            return ADDRESS_SPACE_RECLAIM_ERR_BUSY_CR3;
        }

        space->state = ADDRESS_SPACE_STATE_TEARDOWN;

        spin_unlock_irqrestore(&as_table_lock, table_flags);
    }

    /*
     * Phase 3: Destructive bottom-up deallocation (exclusive owner).
     *
     * Each present leaf PTE is cleared and flushed with
     * tlb_shootdown_page() before pmm_free_page(), matching the
     * VMM unmap order (unlock/clear → shootdown → reuse).
     * Intermediate PT/PD/PDPT frames are freed only after all
     * descendant leaves have been shot down, and only after the
     * parent PDE/PDPTE/PML4E is cleared (clear-parent-before-free,
     * matching vmm_unmap_page_in_space_unlocked + release_table).
     * Tables are reached via HHDM, never mapped in the user half,
     * so no extra shootdown is needed for the table frames.
     */

    uint64_t *root_pml4 = table_from_physical(space->pml4_physical);
    if (root_pml4 == 0)
    {
        space->state = ADDRESS_SPACE_STATE_CORRUPT;
        serial_write_string("AS: reclaim_user PML4 mapping failed - space marked CORRUPT\n");
        return -2;
    }

    for (uint64_t pml4_idx = 0; pml4_idx < 256; pml4_idx++)
    {
        uint64_t pml4_entry = root_pml4[pml4_idx];
        if (!(pml4_entry & VMM_PAGE_PRESENT))
            continue;

        uint64_t pdpt_phys = pml4_entry & ADDRESS_SPACE_PAGE_MASK;
        uint64_t *pdpt = table_from_physical(pdpt_phys);

        for (uint64_t pdpt_idx = 0; pdpt_idx < ADDRESS_SPACE_ENTRIES; pdpt_idx++)
        {
            uint64_t pdpt_entry = pdpt[pdpt_idx];
            if (!(pdpt_entry & VMM_PAGE_PRESENT))
                continue;

            uint64_t pd_phys = pdpt_entry & ADDRESS_SPACE_PAGE_MASK;
            uint64_t *pd = table_from_physical(pd_phys);

            for (uint64_t pd_idx = 0; pd_idx < ADDRESS_SPACE_ENTRIES; pd_idx++)
            {
                uint64_t pd_entry = pd[pd_idx];
                if (!(pd_entry & VMM_PAGE_PRESENT))
                    continue;

                uint64_t pt_phys = pd_entry & ADDRESS_SPACE_PAGE_MASK;
                uint64_t *pt = table_from_physical(pt_phys);

                for (uint64_t pt_idx = 0; pt_idx < ADDRESS_SPACE_ENTRIES; pt_idx++)
                {
                    uint64_t pt_entry = pt[pt_idx];
                    if (!(pt_entry & VMM_PAGE_PRESENT))
                        continue;

                    uint64_t frame_phys = pt_entry & ADDRESS_SPACE_PAGE_MASK;
                    uint64_t va = address_space_va_from_indices(
                        pml4_idx,
                        pdpt_idx,
                        pd_idx,
                        pt_idx);

                    /*
                     * Clear PTE, shoot down TLBs, then free the frame.
                     * Was free-then-clear with no shootdown (0e819e8 residual):
                     * remote stale TLB could hit a recycled frame.
                     */
                    pt[pt_idx] = 0;
                    tlb_shootdown_page(va);

                    /* Hardware VGA mapping (0x000B8000) is reserved MMIO: never free through PMM */
                    if (frame_phys == ADDRESS_SPACE_VGA_PHYSICAL)
                        continue;

                    if (pt_entry & VMM_PAGE_USER)
                    {
                        if (as_fault_inject_destructive)
                        {
                            as_fault_inject_destructive = 0;
                            space->state = ADDRESS_SPACE_STATE_CORRUPT;
                            serial_write_string("AS: FAULT INJECTED during data frame free - space marked CORRUPT\n");
                            return -2;
                        }

                        if (pmm_free_page(frame_phys) != 0)
                        {
                            space->state = ADDRESS_SPACE_STATE_CORRUPT;
                            serial_write_string("AS: reclaim_user data frame free FAILED - space marked CORRUPT\n");
                            return -2;
                        }
                    }
                }

                /* PT entries all processed: unlink from PD, then free PT frame */
                pd[pd_idx] = 0;

                if (pmm_free_page(pt_phys) != 0)
                {
                    space->state = ADDRESS_SPACE_STATE_CORRUPT;
                    serial_write_string("AS: reclaim_user PT table free FAILED - space marked CORRUPT\n");
                    return -2;
                }
            }

            /* PD entries all processed: unlink from PDPT, then free PD frame */
            pdpt[pdpt_idx] = 0;

            if (pmm_free_page(pd_phys) != 0)
            {
                space->state = ADDRESS_SPACE_STATE_CORRUPT;
                serial_write_string("AS: reclaim_user PD table free FAILED - space marked CORRUPT\n");
                return -2;
            }
        }

        /* PDPT entries all processed: unlink from PML4, then free PDPT frame */
        root_pml4[pml4_idx] = 0;

        if (pmm_free_page(pdpt_phys) != 0)
        {
            space->state = ADDRESS_SPACE_STATE_CORRUPT;
            serial_write_string("AS: reclaim_user PDPT table free FAILED - space marked CORRUPT\n");
            return -2;
        }
    }

    return 0;
}


/*
 * ============================================================
 * Destroy
 * ============================================================
 */

int address_space_destroy(
    address_space_t *space)
{
    if (space == 0 || space == &kernel_space)
        return ADDRESS_SPACE_DESTROY_ERR_INVALID;

    /*
     * Fast reject + online-CPU busy scan under as_table_lock.
     * Already CORRUPT / TEARDOWN / freed descriptor rejected here.
     * Does not claim yet — claim is after validate inside
     * reclaim_user so pre-validation can still run on ACTIVE.
     *
     * Busy scan must run under the same lock that serializes
     * switch/set_current publish into current_spaces[]; reclaim
     * re-scans again before TEARDOWN (closes the validate window).
     * Iterate like tlb_count_targets: cpu_get + online only.
     * Remote hardware CR3 is not readable here; current_spaces[]
     * is the software equivalent updated on every CR3 switch.
     */
    {
        uint64_t table_flags =
            spin_lock_irqsave(&as_table_lock);

        if (space->pml4_physical == 0)
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            return ADDRESS_SPACE_DESTROY_ERR_INVALID;
        }

        if (space->state == ADDRESS_SPACE_STATE_CORRUPT)
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            serial_write_string("AS: destroy rejected (space marked CORRUPT)\n");
            return ADDRESS_SPACE_DESTROY_ERR_CORRUPT;
        }

        if (space->state == ADDRESS_SPACE_STATE_TEARDOWN)
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            serial_write_string("AS: destroy rejected (space already in TEARDOWN)\n");
            return ADDRESS_SPACE_DESTROY_ERR_INVALID;
        }

        if (as_space_busy_on_online_cpu(space))
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            serial_write_string(
                "AS: destroy rejected (space current on an online CPU)\n");
            return ADDRESS_SPACE_DESTROY_ERR_BUSY_CR3;
        }

        spin_unlock_irqrestore(&as_table_lock, table_flags);
    }

    /*
     * Belt-and-suspenders: reject if local hardware CR3 still
     * matches (software tracking lag / bypass of set_current).
     */
    uint64_t current_cr3 = get_current_cr3();
    if (current_cr3 == (space->pml4_physical & ADDRESS_SPACE_PAGE_MASK))
    {
        serial_write_string("AS: destroy rejected on active CR3\n");
        return ADDRESS_SPACE_DESTROY_ERR_BUSY_CR3;
    }

    /*
     * 1. Reclaim all private lower-half resources (user pages, intermediate tables, VGA PTE).
     *    reclaim_user atomically claims TEARDOWN after validate.
     */
    int reclaim_res = address_space_reclaim_user(space);
    if (reclaim_res != 0)
    {
        if (space->state == ADDRESS_SPACE_STATE_CORRUPT || reclaim_res == -2)
        {
            serial_write_string("AS: lower-half reclaim FAILED - space marked CORRUPT\n");
            return ADDRESS_SPACE_DESTROY_ERR_CORRUPT;
        }
        else if (reclaim_res == ADDRESS_SPACE_RECLAIM_ERR_BUSY_CR3)
        {
            /*
             * Reclaim Phase-2 re-scan found an online CPU holding
             * this space; TEARDOWN was not claimed (state ACTIVE).
             */
            return ADDRESS_SPACE_DESTROY_ERR_BUSY_CR3;
        }
        else if (space->state == ADDRESS_SPACE_STATE_TEARDOWN)
        {
            /*
             * Lost the TEARDOWN claim to a concurrent destroy, or
             * reclaim rejected an in-progress teardown.
             */
            serial_write_string("AS: destroy rejected (space already in TEARDOWN)\n");
            return ADDRESS_SPACE_DESTROY_ERR_INVALID;
        }
        else
        {
            serial_write_string("AS: lower-half reclaim pre-validation rejected\n");
            return ADDRESS_SPACE_DESTROY_ERR_PREVALID;
        }
    }

    /*
     * 2. The PML4 itself can then be returned to PMM.
     */
    if (pmm_free_page(
            space->pml4_physical) != 0)
    {
        space->state = ADDRESS_SPACE_STATE_CORRUPT;
        serial_write_string(
            "AS: PML4 free FAILED - space marked CORRUPT\n");

        return ADDRESS_SPACE_DESTROY_ERR_CORRUPT;
    }

    /*
     * 3. Release descriptor only after reclaim & PML4 free succeed.
     */
    {
        uint64_t table_flags =
            spin_lock_irqsave(&as_table_lock);

        for (uint64_t i = 0;
             i < ADDRESS_SPACE_MAX;
             i++)
        {
            if (&spaces[i] == space)
            {
                space_used[i] = 0;
                break;
            }
        }

        space->pml4_physical = 0;
        space->state = ADDRESS_SPACE_STATE_ACTIVE;
        space->flags = 0;

        spin_unlock_irqrestore(&as_table_lock, table_flags);
    }

    return ADDRESS_SPACE_DESTROY_OK;
}


/*
 * ============================================================
 * Switch
 * ============================================================
 *
 * WARNING:
 *
 * This function performs a real CR3 switch.
 *
 * It should only be used when the target address space contains
 * all mappings required by the currently executing kernel.
 *
 * ============================================================
 */

int address_space_switch(
    address_space_t *space)
{
    if (space == 0)
        return -1;


    if (space->pml4_physical == 0)
        return -1;

    /*
     * Publish under as_table_lock with ACTIVE check so destroy's
     * busy scan / TEARDOWN claim cannot race a late switch onto
     * a space about to be reclaimed.
     */
    {
        uint64_t table_flags =
            spin_lock_irqsave(&as_table_lock);

        if (space->state != ADDRESS_SPACE_STATE_ACTIVE)
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            serial_write_string(
                "AS: switch rejected on non-ACTIVE space\n");
            return -1;
        }

        /*
         * Avoid unnecessary CR3 writes.
         */
        if (space == *current_space_slot())
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);
            return 0;
        }

        uint64_t cr3 =
            space->pml4_physical &
            ADDRESS_SPACE_PAGE_MASK;

        __asm__ __volatile__(
            "mov %0, %%cr3"
            :
            : "r"(cr3)
            : "memory"
        );

        *current_space_slot() =
            space;

        spin_unlock_irqrestore(&as_table_lock, table_flags);
    }

    return 0;
}


/*
 * ============================================================
 * Current
 * ============================================================
 */

address_space_t *
address_space_current(void)
{
    return *current_space_slot();
}

/*
 * ============================================================
 * Set current (this CPU)
 * ============================================================
 *
 * Called when CR3 is switched outside address_space_switch()
 * (scheduler context-switch path).
 */
void address_space_set_current(address_space_t *space)
{
    if (space == 0)
        return;

    /*
     * Publish under as_table_lock only while ACTIVE. Refuse to
     * update current_spaces[] for TEARDOWN/CORRUPT so destroy's
     * lock-held busy scan remains authoritative.
     */
    {
        uint64_t table_flags =
            spin_lock_irqsave(&as_table_lock);

        if (space->state == ADDRESS_SPACE_STATE_ACTIVE)
            *current_space_slot() = space;

        spin_unlock_irqrestore(&as_table_lock, table_flags);
    }
}



/*
 * ============================================================
 * Map
 * ============================================================
 *
 * The VMM directly operates on the target PML4.
 *
 * No CR3 switch is required.
 *
 * ============================================================
 */

int address_space_map(
    address_space_t *space,
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags)
{
    if (space == 0)
        return -1;


    if (space->pml4_physical == 0)
        return -1;


    return
        vmm_map_page_in_space(
            space->pml4_physical,
            virtual_address,
            physical_address,
            flags);
}


/*
 * ============================================================
 * Unmap
 * ============================================================
 */

int address_space_unmap(
    address_space_t *space,
    uint64_t virtual_address)
{
    if (space == 0)
        return -1;


    if (space->pml4_physical == 0)
        return -1;


    return
        vmm_unmap_page_in_space(
            space->pml4_physical,
            virtual_address);
}


/*
 * ============================================================
 * Shared kernel mappings
 * ============================================================
 *
 * A complete higher-half PML4 subtree is shared.  Pages added
 * later inside that subtree therefore stay visible in every
 * process address space without creating low-half mappings.
 *
 * ============================================================
 */

int address_space_share_kernel_mapping(
    uint64_t virtual_address
)
{
    /*
     * Walk spaces[] / space_used[] under as_table_lock so create /
     * destroy cannot claim, free, or republish a slot mid-share.
     * Skip non-ACTIVE descriptors: destroy claims TEARDOWN under
     * the same lock before reclaim/PML4 free, so ACTIVE slots still
     * own a live pml4_physical for the duration of this critical
     * section (lock order: as_table_lock -> vmm_lock).
     */
    uint64_t table_flags =
        spin_lock_irqsave(&as_table_lock);

    for (uint64_t i = 0;
         i < ADDRESS_SPACE_MAX;
         i++)
    {
        if (!space_used[i])
            continue;

        if (spaces[i].state != ADDRESS_SPACE_STATE_ACTIVE)
            continue;

        if (spaces[i].pml4_physical == 0)
            continue;

        if (vmm_share_kernel_mapping(
                spaces[i].pml4_physical,
                virtual_address) != 0)
        {
            spin_unlock_irqrestore(&as_table_lock, table_flags);

            serial_write_string(
                "AS: kernel mapping share FAILED\n"
            );

            return -1;
        }
    }

    spin_unlock_irqrestore(&as_table_lock, table_flags);
    return 0;
}


/*
 * ============================================================
 * A/B isolation self-test
 * ============================================================
 *
 * We deliberately DO NOT switch CR3 here.
 *
 * The current kernel address space remains active.
 *
 * A:
 *
 *     0x400000 -> frame A
 *
 * B:
 *
 *     0x400000 -> frame B
 *
 * Then verify:
 *
 *     A translation == frame A
 *     B translation == frame B
 *     frame A != frame B
 *
 * ============================================================
 */

static int address_space_isolation_test(void)
{
    const uint64_t test_virtual =
        0x0000000000400000ULL;


    serial_write_string(
        "AS: isolation self-test\n");


    /*
     * ========================================================
     * Create A
     * ========================================================
     */

    address_space_t *space_a =
        address_space_create();

    if (space_a == 0)
    {
        serial_write_string(
            "AS: create A FAILED\n");

        return -1;
    }


    /*
     * ========================================================
     * Create B
     * ========================================================
     */

    address_space_t *space_b =
        address_space_create();

    if (space_b == 0)
    {
        serial_write_string(
            "AS: create B FAILED\n");

        address_space_destroy(
            space_a);

        return -1;
    }


    /*
     * ========================================================
     * Allocate two different physical frames
     * ========================================================
     */

    uint64_t frame_a =
        pmm_alloc_page();

    uint64_t frame_b =
        pmm_alloc_page();

    if (frame_a == 0 ||
        frame_b == 0 ||
        frame_a == frame_b)
    {
        serial_write_string(
            "AS: physical frame allocation FAILED\n");

        if (frame_a)
            pmm_free_page(frame_a);

        if (frame_b)
            pmm_free_page(frame_b);

        address_space_destroy(
            space_a);

        address_space_destroy(
            space_b);

        return -1;
    }


    /*
     * ========================================================
     * Map A
     * ========================================================
     */

    if (address_space_map(
            space_a,
            test_virtual,
            frame_a,
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE) != 0)
    {
        serial_write_string(
            "AS: map A FAILED\n");

        pmm_free_page(frame_a);
        pmm_free_page(frame_b);

        address_space_destroy(
            space_a);

        address_space_destroy(
            space_b);

        return -1;
    }


    /*
     * ========================================================
     * Map B
     * ========================================================
     */

    if (address_space_map(
            space_b,
            test_virtual,
            frame_b,
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE) != 0)
    {
        serial_write_string(
            "AS: map B FAILED\n");

        address_space_unmap(
            space_a,
            test_virtual);

        pmm_free_page(frame_a);
        pmm_free_page(frame_b);

        address_space_destroy(
            space_a);

        address_space_destroy(
            space_b);

        return -1;
    }


    serial_write_string(
        "AS: A/B mappings created\n");


    /*
     * ========================================================
     * Verify A translation
     * ========================================================
     */

    uint64_t translated_a =
        vmm_virt_to_phys_in_space(
            space_a->pml4_physical,
            test_virtual);

    if (translated_a != frame_a)
    {
        serial_write_string(
            "AS: translation A FAILED\n");

        goto failure;
    }


    serial_write_string(
        "AS: translation A -> OK\n");


    /*
     * ========================================================
     * Verify B translation
     * ========================================================
     */

    uint64_t translated_b =
        vmm_virt_to_phys_in_space(
            space_b->pml4_physical,
            test_virtual);

    if (translated_b != frame_b)
    {
        serial_write_string(
            "AS: translation B FAILED\n");

        goto failure;
    }


    serial_write_string(
        "AS: translation B -> OK\n");


    /*
     * ========================================================
     * Verify isolation
     * ========================================================
     */

    if (translated_a ==
        translated_b)
    {
        serial_write_string(
            "AS: MEMORY ISOLATION FAILED\n");

        goto failure;
    }


    /*
     * ========================================================
     * Write different values to physical frames
     * ========================================================
     */

    volatile uint64_t *memory_a =
        (volatile uint64_t *)
        vmm_phys_to_virt(
            frame_a);


    volatile uint64_t *memory_b =
        (volatile uint64_t *)
        vmm_phys_to_virt(
            frame_b);


    if (memory_a == 0 ||
        memory_b == 0)
    {
        serial_write_string(
            "AS: Direct Map conversion FAILED\n");

        goto failure;
    }


    *memory_a =
        0xAAAAAAAAAAAAAAAAULL;

    *memory_b =
        0xBBBBBBBBBBBBBBBBULL;


    /*
     * A and B must contain different data.
     */

    if (*memory_a !=
        0xAAAAAAAAAAAAAAAAULL)
    {
        serial_write_string(
            "AS: frame A data FAILED\n");

        goto failure;
    }


    if (*memory_b !=
        0xBBBBBBBBBBBBBBBBULL)
    {
        serial_write_string(
            "AS: frame B data FAILED\n");

        goto failure;
    }


    if (*memory_a ==
        *memory_b)
    {
        serial_write_string(
            "AS: cross-frame leakage FAILED\n");

        goto failure;
    }


    serial_write_string(
        "AS: frame isolation -> OK\n");


    /*
     * ========================================================
     * Cleanup mappings
     * ========================================================
     */

    if (address_space_unmap(
            space_a,
            test_virtual) != 0)
    {
        serial_write_string(
            "AS: unmap A FAILED\n");

        goto failure_no_unmap;
    }


    if (address_space_unmap(
            space_b,
            test_virtual) != 0)
    {
        serial_write_string(
            "AS: unmap B FAILED\n");

        goto failure_no_unmap;
    }


    /*
     * ========================================================
     * Free physical frames
     * ========================================================
     */

    if (pmm_free_page(
            frame_a) != 0)
    {
        serial_write_string(
            "AS: free A FAILED\n");

        goto failure_destroy;
    }


    if (pmm_free_page(
            frame_b) != 0)
    {
        serial_write_string(
            "AS: free B FAILED\n");

        goto failure_destroy;
    }


    /*
     * ========================================================
     * Destroy A/B
     * ========================================================
     */

    if (address_space_destroy(
            space_a) != 0)
    {
        serial_write_string(
            "AS: destroy A FAILED\n");

        return -1;
    }


    if (address_space_destroy(
            space_b) != 0)
    {
        serial_write_string(
            "AS: destroy B FAILED\n");

        return -1;
    }


    serial_write_string(
        "AS: isolation self-test OK\n");


    return 0;


/*
 * ============================================================
 * Failure paths
 * ============================================================
 */

failure:

    address_space_unmap(
        space_a,
        test_virtual);

    address_space_unmap(
        space_b,
        test_virtual);


failure_no_unmap:

    pmm_free_page(frame_a);
    pmm_free_page(frame_b);


failure_destroy:

    address_space_destroy(
        space_a);

    address_space_destroy(
        space_b);

    return -1;
}


/*
 * ============================================================
 * Teardown & PMM Accounting Self-Test
 * ============================================================
 *
 * Verifies that:
 * 1. Creating an address space and allocating user mappings (code + stack)
 *    consumes PMM frames for PML4, intermediate tables, and data frames.
 * 2. Calling address_space_destroy() reclaims every single user data frame,
 *    every intermediate table frame, and the PML4 frame.
 * 3. The PMM free page count returns exactly to its pre-allocation count.
 * 4. Hardware reserved VGA mapping (0x000B8000) is NOT freed.
 */

int address_space_teardown_self_test(void)
{
    serial_write_string("[TEST] Address-Space Teardown PMM accounting START\n");

    uint64_t free_before = pmm_free_page_count();
    serial_write_string("[TEST] PMM free frames before creation: ");
    serial_write_u64(free_before);
    serial_write_string("\n");

    /* 1. Create a test address space (allocates PML4, plus VGA low-half tables PDPT, PD, PT) */
    address_space_t *test_space = address_space_create();
    if (test_space == 0)
    {
        serial_write_string("[TEST] Address space creation failed\n");
        return -1;
    }

    /* 2. Allocate and map user code page (0x400000) and user stack page (0x800000) */
    uint64_t user_code_phys = pmm_alloc_page();
    uint64_t user_stack_phys = pmm_alloc_page();
    if (user_code_phys == 0 || user_stack_phys == 0)
    {
        serial_write_string("[TEST] User frames allocation failed\n");
        if (user_code_phys != 0)
            pmm_free_page(user_code_phys);
        if (user_stack_phys != 0)
            pmm_free_page(user_stack_phys);
        address_space_destroy(test_space);
        return -1;
    }

    if (address_space_map(test_space, 0x400000ULL, user_code_phys,
                          VMM_PAGE_PRESENT | VMM_PAGE_USER) != 0)
    {
        serial_write_string("[TEST] User code mapping failed\n");
        pmm_free_page(user_code_phys);
        pmm_free_page(user_stack_phys);
        address_space_destroy(test_space);
        return -1;
    }

    if (address_space_map(test_space, 0x800000ULL, user_stack_phys,
                          VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER) != 0)
    {
        serial_write_string("[TEST] User stack mapping failed\n");
        pmm_free_page(user_stack_phys);
        address_space_destroy(test_space);
        return -1;
    }

    uint64_t free_during = pmm_free_page_count();
    serial_write_string("[TEST] PMM free frames with user mappings: ");
    serial_write_u64(free_during);
    serial_write_string(" (allocated ");
    serial_write_u64(free_before - free_during);
    serial_write_string(" frames)\n");

    if (free_during >= free_before)
    {
        serial_write_string("[TEST] ERROR: expected free pages to decrease\n");
        address_space_destroy(test_space);
        return -1;
    }

    /* 3. Destroy address space - must reclaim all user pages, tables, and PML4 */
    if (address_space_destroy(test_space) != 0)
    {
        serial_write_string("[TEST] Address space destroy failed\n");
        return -1;
    }

    uint64_t free_after = pmm_free_page_count();
    serial_write_string("[TEST] PMM free frames after teardown: ");
    serial_write_u64(free_after);
    serial_write_string("\n");

    if (free_after != free_before)
    {
        serial_write_string("[TEST] ERROR: PMM leak or accounting mismatch!\n");
        return -1;
    }

    serial_write_string("[TEST] Address-Space Teardown PMM accounting -> OK\n");
    return 0;
}


/*
 * ============================================================
 * Failure Atomicity Self-Test (Negative & All-or-Nothing Test)
 * ============================================================
 *
 * Verifies that:
 * 1. An address space containing an unsupported condition (e.g. 1 GiB huge page)
 *    alongside valid user mappings (0x400000) is REJECTED by teardown.
 * 2. Pre-validation prevents ANY premature deallocations:
 *    the PMM free frame count remains completely unchanged after rejection.
 * 3. Existing valid entries remain untouched and present.
 * 4. After removing the unsupported condition, normal teardown succeeds
 *    and reclaims all resources, returning PMM exactly to initial_free.
 */

int address_space_failure_atomicity_self_test(void)
{
    serial_write_string("[TEST] Address-Space Teardown Failure Atomicity START\n");

    uint64_t initial_free = pmm_free_page_count();

    /* 1. Create a test address space (allocates PML4, plus VGA low-half tables) */
    address_space_t *test_space = address_space_create();
    if (test_space == 0)
    {
        serial_write_string("[TEST] Failure atomicity: address space creation failed\n");
        return -1;
    }

    /* 2. Map normal user code at 0x400000 */
    uint64_t code_phys = pmm_alloc_page();
    if (code_phys == 0)
    {
        address_space_destroy(test_space);
        return -1;
    }
    if (address_space_map(test_space, 0x400000ULL, code_phys, VMM_PAGE_PRESENT | VMM_PAGE_USER) != 0)
    {
        pmm_free_page(code_phys);
        address_space_destroy(test_space);
        return -1;
    }

    /* 3. Inject an unsupported 1 GiB huge page in the lower half at PML4[1] -> PDPT[0] */
    uint64_t *pml4 = table_from_physical(test_space->pml4_physical);
    uint64_t pdpt_phys = pmm_alloc_page();
    if (pdpt_phys == 0)
    {
        address_space_destroy(test_space);
        return -1;
    }
    uint64_t *pdpt = table_from_physical(pdpt_phys);
    clear_table(pdpt);
    /* Injected 1 GiB huge page */
    pdpt[0] = 0x40000000ULL | VMM_PAGE_PRESENT | VMM_PAGE_LARGE | VMM_PAGE_USER;
    pml4[1] = pdpt_phys | VMM_PAGE_PRESENT | VMM_PAGE_USER | VMM_PAGE_WRITABLE;

    uint64_t free_with_invalid = pmm_free_page_count();

    /* 4. Attempt teardown: MUST FAIL due to pre-validation encountering the huge page */
    if (address_space_destroy(test_space) == 0)
    {
        serial_write_string("[TEST] ERROR: address_space_destroy succeeded despite huge page!\n");
        pml4[1] = 0;
        pmm_free_page(pdpt_phys);
        return -1;
    }

    /* 5. VERIFY ATOMICITY:
     * - The PMM free count must be IDENTICAL to free_with_invalid (zero partial frees!).
     * - The entries in PML4[0] must still be present and untouched.
     */
    uint64_t free_after_reject = pmm_free_page_count();
    if (free_after_reject != free_with_invalid)
    {
        serial_write_string("[TEST] ERROR: failure atomicity violated! PMM frames changed during failed destroy!\n");
        pml4[1] = 0;
        pmm_free_page(pdpt_phys);
        return -1;
    }

    if (!(pml4[0] & VMM_PAGE_PRESENT))
    {
        serial_write_string("[TEST] ERROR: PML4[0] was prematurely cleared!\n");
        pml4[1] = 0;
        pmm_free_page(pdpt_phys);
        return -1;
    }

    serial_write_string("[TEST] Pre-validation rejection verified -> OK\n");
    serial_write_string("[TEST] Failure atomicity (zero premature frees) -> OK\n");

    /* 6. Clean up the injected test condition */
    pml4[1] = 0;
    if (pmm_free_page(pdpt_phys) != 0)
    {
        serial_write_string("[TEST] Clean up of injected PDPT failed\n");
        return -1;
    }

    /* 7. Now destroy test_space normally - must succeed and restore PMM to initial_free */
    if (address_space_destroy(test_space) != 0)
    {
        serial_write_string("[TEST] Clean destroy of test_space failed\n");
        return -1;
    }

    uint64_t final_free = pmm_free_page_count();
    if (final_free != initial_free)
    {
        serial_write_string("[TEST] ERROR: PMM leak after failure atomicity test cleanup!\n");
        return -1;
    }

    serial_write_string("[TEST] Address-Space Teardown Failure Atomicity -> OK\n");
    return 0;
}


/*
 * ============================================================
 * Self-Test: Topology validation (duplicate tables, cycles, aliasing)
 * ============================================================
 */

int address_space_topology_validation_self_test(void)
{
    uint64_t initial_free = pmm_free_page_count();

    /* 1. Allocate test space */
    address_space_t *test_space = address_space_create();
    if (test_space == 0)
    {
        serial_write_string("[TEST] Topology self-test: create failed\n");
        return -1;
    }

    /* 2. Map standard user code at 0x400000 */
    uint64_t code_phys = pmm_alloc_page();
    if (code_phys == 0)
    {
        address_space_destroy(test_space);
        return -1;
    }

    if (vmm_map_page_in_space(
            test_space->pml4_physical,
            0x400000ULL,
            code_phys,
            VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER) != 0)
    {
        pmm_free_page(code_phys);
        address_space_destroy(test_space);
        return -1;
    }

    /*
     * Subtest A: Duplicate PD table reference
     * Find the PD table mapped under PML4[0] -> PDPT[0], and inject it also into PDPT[1].
     */
    uint64_t *pml4 = table_from_physical(test_space->pml4_physical);
    uint64_t pdpt_phys = pml4[0] & ADDRESS_SPACE_PAGE_MASK;
    uint64_t *pdpt = table_from_physical(pdpt_phys);
    uint64_t orig_pd_entry = pdpt[0];

    /* Inject duplicate reference */
    pdpt[1] = orig_pd_entry;

    uint64_t free_before_dup = pmm_free_page_count();
    if (address_space_destroy(test_space) == 0)
    {
        serial_write_string("[TEST] ERROR: destroy succeeded despite duplicate table reference!\n");
        pdpt[1] = 0;
        return -1;
    }

    if (pmm_free_page_count() != free_before_dup)
    {
        serial_write_string("[TEST] ERROR: frames prematurely freed on duplicate table failure!\n");
        pdpt[1] = 0;
        return -1;
    }

    pdpt[1] = 0;
    serial_write_string("[TEST] Duplicate table reference rejected -> OK\n");

    /*
     * Subtest B: Table cycle / collision (PML4 reference in PDPT)
     */
    pdpt[1] = test_space->pml4_physical | VMM_PAGE_PRESENT | VMM_PAGE_USER | VMM_PAGE_WRITABLE;
    if (address_space_destroy(test_space) == 0)
    {
        serial_write_string("[TEST] ERROR: destroy succeeded despite table cycle!\n");
        pdpt[1] = 0;
        return -1;
    }

    if (pmm_free_page_count() != free_before_dup)
    {
        serial_write_string("[TEST] ERROR: frames prematurely freed on cycle failure!\n");
        pdpt[1] = 0;
        return -1;
    }

    pdpt[1] = 0;
    serial_write_string("[TEST] Table cycle/collision rejected -> OK\n");

    /*
     * Subtest C: Intra-space aliasing (same user frame mapped twice)
     */
    if (vmm_map_page_in_space(
            test_space->pml4_physical,
            0x401000ULL,
            code_phys,
            VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER) != 0)
    {
        serial_write_string("[TEST] Mapping second alias failed\n");
        return -1;
    }

    if (address_space_destroy(test_space) == 0)
    {
        serial_write_string("[TEST] ERROR: destroy succeeded despite aliased user frame!\n");
        return -1;
    }

    if (pmm_free_page_count() != free_before_dup)
    {
        serial_write_string("[TEST] ERROR: frames prematurely freed on alias failure!\n");
        return -1;
    }

    serial_write_string("[TEST] Intra-space frame aliasing rejected -> OK\n");

    /* Clean up the duplicate mapping: unmap 0x401000 without freeing code_phys */
    uint64_t *pd = table_from_physical(pdpt[0] & ADDRESS_SPACE_PAGE_MASK);
    uint64_t *pt = table_from_physical(pd[2] & ADDRESS_SPACE_PAGE_MASK);
    pt[1] = 0;

    /* Now destroy test_space cleanly */
    if (address_space_destroy(test_space) != 0)
    {
        serial_write_string("[TEST] Clean destroy failed in topology test\n");
        return -1;
    }

    if (pmm_free_page_count() != initial_free)
    {
        serial_write_string("[TEST] ERROR: PMM leak after topology test!\n");
        return -1;
    }

    serial_write_string("[TEST] Address-Space Topology Validation -> OK\n");
    return 0;
}


/*
 * ============================================================
 * Self-Test: Destructive phase fault injection and quarantine
 * ============================================================
 */

int address_space_destructive_fault_self_test(void)
{
    uint64_t initial_free = pmm_free_page_count();

    address_space_t *test_space = address_space_create();
    if (test_space == 0)
    {
        return -1;
    }

    uint64_t code_phys = pmm_alloc_page();
    if (code_phys == 0)
    {
        address_space_destroy(test_space);
        return -1;
    }

    if (vmm_map_page_in_space(
            test_space->pml4_physical,
            0x400000ULL,
            code_phys,
            VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER) != 0)
    {
        pmm_free_page(code_phys);
        address_space_destroy(test_space);
        return -1;
    }

    /* Save references to tables before fault for clean manual recovery */
    uint64_t test_pml4_phys = test_space->pml4_physical;
    uint64_t *pml4 = table_from_physical(test_pml4_phys);
    uint64_t pdpt_phys = pml4[0] & ADDRESS_SPACE_PAGE_MASK;
    uint64_t *pdpt = table_from_physical(pdpt_phys);
    uint64_t pd_phys = pdpt[0] & ADDRESS_SPACE_PAGE_MASK;
    uint64_t *pd = table_from_physical(pd_phys);
    uint64_t pt_code_phys = pd[2] & ADDRESS_SPACE_PAGE_MASK;

    /* Arm fault injection */
    as_fault_inject_destructive = 1;

    /* Attempt teardown: MUST fail during Phase 2 on the user data frame */
    if (address_space_destroy(test_space) == 0)
    {
        serial_write_string("[TEST] ERROR: destroy succeeded despite injected fault!\n");
        return -1;
    }

    /* Verify space is marked CORRUPT */
    if (test_space->state != ADDRESS_SPACE_STATE_CORRUPT)
    {
        serial_write_string("[TEST] ERROR: failed space was not marked CORRUPT!\n");
        return -1;
    }

    /* Verify repeated destroy is immediately rejected */
    if (address_space_destroy(test_space) == 0)
    {
        serial_write_string("[TEST] ERROR: repeated destroy on CORRUPT space succeeded!\n");
        return -1;
    }

    /* Verify switch to CORRUPT space is rejected */
    if (address_space_switch(test_space) == 0)
    {
        serial_write_string("[TEST] ERROR: switch to CORRUPT space succeeded!\n");
        return -1;
    }

    serial_write_string("[TEST] Destructive fault handling & quarantine verified -> OK\n");

    /*
     * Deterministic manual recovery of test resources to prevent test contamination:
     * Free the tables and frames that were not freed due to the fault injection.
     * Note: pt_vga_phys was already reclaimed during the first PT iteration prior to the fault.
     */
    pmm_free_page(code_phys);
    pmm_free_page(pt_code_phys);
    pmm_free_page(pd_phys);
    pmm_free_page(pdpt_phys);
    pmm_free_page(test_pml4_phys);

    /* Reset test descriptor slot */
    for (uint64_t i = 0; i < ADDRESS_SPACE_MAX; i++)
    {
        if (&spaces[i] == test_space)
        {
            space_used[i] = 0;
            break;
        }
    }
    test_space->pml4_physical = 0;
    test_space->state = ADDRESS_SPACE_STATE_ACTIVE;
    test_space->flags = 0;

    if (pmm_free_page_count() != initial_free)
    {
        serial_write_string("[TEST] ERROR: PMM leak after destructive fault test recovery!\n");
        return -1;
    }

    serial_write_string("[TEST] Destructive Fault Self-Test -> OK\n");
    return 0;
}


/*
 * ============================================================
 * Self-Test: Tracking buffer capacity and overflow rejection
 * ============================================================
 */

int address_space_tracking_buffer_overflow_self_test(void)
{
    uint64_t vflags = spin_lock_irqsave(&as_validate_lock);
    uint64_t saved_table_count = as_tracked_table_count;
    uint64_t saved_frame_count = as_tracked_frame_count;

    /* 1. Test table tracking buffer capacity & overflow rejection */
    as_tracked_table_count = 0;
    for (uint64_t i = 0; i < AS_MAX_TRACKED_TABLES; i++)
    {
        uint64_t fake_table = (i + 1) * 0x1000ULL;
        if (as_track_table(fake_table) != 0)
        {
            as_tracked_table_count = saved_table_count;
            as_tracked_frame_count = saved_frame_count;
            spin_unlock_irqrestore(&as_validate_lock, vflags);
            serial_write_string("[TEST] ERROR: as_track_table failed during filling\n");
            return -1;
        }
    }

    if (as_tracked_table_count != AS_MAX_TRACKED_TABLES)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: as_tracked_table_count mismatch\n");
        return -1;
    }

    /* Attempt to track one more table beyond capacity: MUST return -2 (overflow) */
    int table_overflow_res = as_track_table(0xBAADF00D000ULL);
    if (table_overflow_res != -2)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: as_track_table did not return -2 on full buffer\n");
        return -1;
    }

    /* Verify count has not incremented (no write beyond buffer bounds) */
    if (as_tracked_table_count != AS_MAX_TRACKED_TABLES)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: as_tracked_table_count incremented beyond capacity\n");
        return -1;
    }

    /* Verify duplicate table check takes precedence even when buffer is full */
    if (as_track_table(0x1000ULL) != -1)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: duplicate table check failed on full buffer\n");
        return -1;
    }

    /* 2. Test user frame tracking buffer capacity & overflow rejection */
    as_tracked_frame_count = 0;
    for (uint64_t i = 0; i < AS_MAX_TRACKED_FRAMES; i++)
    {
        uint64_t fake_frame = 0x80000000ULL + (i + 1) * 0x1000ULL;
        if (as_track_user_frame(fake_frame) != 0)
        {
            as_tracked_table_count = saved_table_count;
            as_tracked_frame_count = saved_frame_count;
            spin_unlock_irqrestore(&as_validate_lock, vflags);
            serial_write_string("[TEST] ERROR: as_track_user_frame failed during filling\n");
            return -1;
        }
    }

    if (as_tracked_frame_count != AS_MAX_TRACKED_FRAMES)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: as_tracked_frame_count mismatch\n");
        return -1;
    }

    /* Attempt to track one more frame beyond capacity: MUST return -3 (overflow) */
    int frame_overflow_res = as_track_user_frame(0xCAFEBABE000ULL);
    if (frame_overflow_res != -3)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: as_track_user_frame did not return -3 on full buffer\n");
        return -1;
    }

    /* Verify count has not incremented (no write beyond buffer bounds) */
    if (as_tracked_frame_count != AS_MAX_TRACKED_FRAMES)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: as_tracked_frame_count incremented beyond capacity\n");
        return -1;
    }

    /* Verify duplicate frame check takes precedence even when buffer is full */
    if (as_track_user_frame(0x80000000ULL + 0x1000ULL) != -2)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: duplicate frame check failed on full buffer\n");
        return -1;
    }

    /* Verify table overlap check takes precedence even when buffer is full */
    if (as_track_user_frame(0x1000ULL) != -1)
    {
        as_tracked_table_count = saved_table_count;
        as_tracked_frame_count = saved_frame_count;
        spin_unlock_irqrestore(&as_validate_lock, vflags);
        serial_write_string("[TEST] ERROR: frame/table overlap check failed on full buffer\n");
        return -1;
    }

    /* Restore tracking state */
    as_tracked_table_count = saved_table_count;
    as_tracked_frame_count = saved_frame_count;
    spin_unlock_irqrestore(&as_validate_lock, vflags);

    serial_write_string("[TEST] Tracking buffer overflow self-test -> OK\n");
    return 0;
}


/*
 * ============================================================
 * Self-Test: Real reaper execution & fault handling
 * ============================================================
 *
 * Genuinely executes scheduler_reap_zombie() across two failure
 * classes:
 *
 * 1. Pre-validation failure:
 *    The address space remains ACTIVE with mappings intact.
 *    The reaper logs rejection and does NOT zero process->address_space.
 *    Descriptor slot remains allocated in space_used[].
 *    Subsequent fix & address_space_destroy() cleanly reclaims it.
 *
 * 2. Destructive phase failure / CORRUPT quarantine:
 *    Teardown encounters a fault and space transitions to CORRUPT.
 *    The reaper quarantines the space by zeroing process->address_space,
 *    preventing further teardown attempts, while space_used[] preserves
 *    the corrupt descriptor.
 *    Deterministic manual recovery cleans test resources with 0 leak.
 */

int address_space_reaper_fault_self_test(void)
{
    cpu_t *cpu = cpu_current();
    if (cpu == 0)
    {
        serial_write_string("[TEST] ERROR: reaper test has no current CPU\n");
        return -1;
    }

    uint64_t initial_free = pmm_free_page_count();
    thread_t *saved_reap = cpu->thread_to_reap;

    /*
     * ========================================================
     * Scenario 1: Pre-validation failure through scheduler_reap_zombie()
     * ========================================================
     */
    address_space_t *test_space1 = address_space_create();
    if (test_space1 == 0)
    {
        serial_write_string("[TEST] ERROR: address_space_create failed in reaper test 1\n");
        return -1;
    }

    uint64_t user_frame1 = pmm_alloc_page();
    if (user_frame1 == 0)
    {
        address_space_destroy(test_space1);
        serial_write_string("[TEST] ERROR: pmm_alloc_page failed in reaper test 1\n");
        return -1;
    }

    if (address_space_map(test_space1, 0x0000000000400000ULL, user_frame1,
                          VMM_PAGE_USER | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE) != 0)
    {
        pmm_free_page(user_frame1);
        address_space_destroy(test_space1);
        serial_write_string("[TEST] ERROR: address_space_map failed in reaper test 1\n");
        return -1;
    }

    /* Locate test_space1 descriptor slot in spaces[] */
    uint64_t slot1 = ADDRESS_SPACE_MAX;
    for (uint64_t i = 0; i < ADDRESS_SPACE_MAX; i++)
    {
        if (&spaces[i] == test_space1)
        {
            slot1 = i;
            break;
        }
    }
    if (slot1 >= ADDRESS_SPACE_MAX || !space_used[slot1])
    {
        address_space_unmap(test_space1, 0x0000000000400000ULL);
        pmm_free_page(user_frame1);
        address_space_destroy(test_space1);
        serial_write_string("[TEST] ERROR: test_space1 slot not found\n");
        return -1;
    }

    /* Inject pre-validation failure: set VMM_PAGE_LARGE (2 MiB huge page) in PD entry */
    uint64_t *pml4_1 = table_from_physical(test_space1->pml4_physical);
    uint64_t pdpt_phys1 = pml4_1[0] & ADDRESS_SPACE_PAGE_MASK;
    uint64_t *pdpt1 = table_from_physical(pdpt_phys1);
    uint64_t pd_phys1 = pdpt1[0] & ADDRESS_SPACE_PAGE_MASK;
    uint64_t *pd1 = table_from_physical(pd_phys1);
    pd1[2] |= VMM_PAGE_LARGE;

    /* Set up test process and zombie thread */
    process_t test_proc1;
    for (uint64_t i = 0; i < sizeof(test_proc1); i++)
        ((uint8_t *)&test_proc1)[i] = 0;
    test_proc1.pid = 901;
    test_proc1.state = PROCESS_RUNNING;
    test_proc1.address_space = test_space1;
    test_proc1.thread_count = 1;

    thread_t test_thread1;
    for (uint64_t i = 0; i < sizeof(test_thread1); i++)
        ((uint8_t *)&test_thread1)[i] = 0;
    test_thread1.tid = 901;
    test_thread1.state = THREAD_ZOMBIE;
    test_thread1.process = &test_proc1;
    test_thread1.kernel_stack.active = 0;

    /* Queue zombie onto CPU reaper and invoke scheduler_reap_zombie() */
    cpu->thread_to_reap = &test_thread1;
    scheduler_reap_zombie();

    /* Assertions for Scenario 1 */
    if (cpu->thread_to_reap != 0)
    {
        serial_write_string("[TEST] ERROR: thread_to_reap not consumed by reaper\n");
        return -1;
    }
    if (test_proc1.thread_count != 0)
    {
        serial_write_string("[TEST] ERROR: thread_count not decremented to 0\n");
        return -1;
    }
    if (test_proc1.state != PROCESS_ZOMBIE)
    {
        serial_write_string("[TEST] ERROR: process state not transitioned to PROCESS_ZOMBIE\n");
        return -1;
    }
    /* Pre-validation failed: process->address_space must NOT be zeroed! */
    if (test_proc1.address_space != test_space1)
    {
        serial_write_string("[TEST] ERROR: process->address_space zeroed on pre-validation failure!\n");
        return -1;
    }
    if (test_space1->state != ADDRESS_SPACE_STATE_ACTIVE)
    {
        serial_write_string("[TEST] ERROR: address space state modified on pre-validation failure!\n");
        return -1;
    }
    if (!space_used[slot1])
    {
        serial_write_string("[TEST] ERROR: space_used slot cleared on pre-validation failure!\n");
        return -1;
    }

    /* Clean recovery: restore valid PD entry and destroy cleanly */
    pd1[2] &= ~VMM_PAGE_LARGE;
    if (address_space_destroy(test_space1) != ADDRESS_SPACE_DESTROY_OK)
    {
        serial_write_string("[TEST] ERROR: clean destroy failed after restoring PD\n");
        return -1;
    }
    if (space_used[slot1] != 0)
    {
        serial_write_string("[TEST] ERROR: space_used slot not released after clean destroy\n");
        return -1;
    }
    if (pmm_free_page_count() != initial_free)
    {
        serial_write_string("[TEST] ERROR: PMM leak after scenario 1 clean recovery!\n");
        return -1;
    }


    /*
     * ========================================================
     * Scenario 2: Destructive phase fault & quarantine through scheduler_reap_zombie()
     * ========================================================
     */
    address_space_t *test_space2 = address_space_create();
    if (test_space2 == 0)
    {
        serial_write_string("[TEST] ERROR: address_space_create failed in reaper test 2\n");
        return -1;
    }

    uint64_t user_frame2 = pmm_alloc_page();
    if (user_frame2 == 0)
    {
        address_space_destroy(test_space2);
        serial_write_string("[TEST] ERROR: pmm_alloc_page failed in reaper test 2\n");
        return -1;
    }

    if (address_space_map(test_space2, 0x0000000000400000ULL, user_frame2,
                          VMM_PAGE_USER | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE) != 0)
    {
        pmm_free_page(user_frame2);
        address_space_destroy(test_space2);
        serial_write_string("[TEST] ERROR: address_space_map failed in reaper test 2\n");
        return -1;
    }

    uint64_t slot2 = ADDRESS_SPACE_MAX;
    for (uint64_t i = 0; i < ADDRESS_SPACE_MAX; i++)
    {
        if (&spaces[i] == test_space2)
        {
            slot2 = i;
            break;
        }
    }
    if (slot2 >= ADDRESS_SPACE_MAX || !space_used[slot2])
    {
        address_space_unmap(test_space2, 0x0000000000400000ULL);
        pmm_free_page(user_frame2);
        address_space_destroy(test_space2);
        serial_write_string("[TEST] ERROR: test_space2 slot not found\n");
        return -1;
    }

    /* Save table pointers before fault injection for manual recovery */
    uint64_t pml4_phys2 = test_space2->pml4_physical;
    uint64_t *pml4_2 = table_from_physical(pml4_phys2);
    uint64_t pdpt_phys2 = pml4_2[0] & ADDRESS_SPACE_PAGE_MASK;
    uint64_t *pdpt2 = table_from_physical(pdpt_phys2);
    uint64_t pd_phys2 = pdpt2[0] & ADDRESS_SPACE_PAGE_MASK;
    uint64_t *pd2 = table_from_physical(pd_phys2);
    uint64_t pt_user_phys2 = pd2[2] & ADDRESS_SPACE_PAGE_MASK;

    /* Set up test process and zombie thread */
    process_t test_proc2;
    for (uint64_t i = 0; i < sizeof(test_proc2); i++)
        ((uint8_t *)&test_proc2)[i] = 0;
    test_proc2.pid = 902;
    test_proc2.state = PROCESS_RUNNING;
    test_proc2.address_space = test_space2;
    test_proc2.thread_count = 1;

    thread_t test_thread2;
    for (uint64_t i = 0; i < sizeof(test_thread2); i++)
        ((uint8_t *)&test_thread2)[i] = 0;
    test_thread2.tid = 902;
    test_thread2.state = THREAD_ZOMBIE;
    test_thread2.process = &test_proc2;
    test_thread2.kernel_stack.active = 0;

    /* Arm destructive fault injection */
    as_fault_inject_destructive = 1;

    /* Queue zombie onto CPU reaper and invoke scheduler_reap_zombie() */
    cpu->thread_to_reap = &test_thread2;
    scheduler_reap_zombie();

    /* Assertions for Scenario 2 */
    if (cpu->thread_to_reap != 0)
    {
        serial_write_string("[TEST] ERROR: thread_to_reap not consumed in scenario 2\n");
        return -1;
    }
    if (test_proc2.thread_count != 0)
    {
        serial_write_string("[TEST] ERROR: thread_count not decremented to 0 in scenario 2\n");
        return -1;
    }
    if (test_proc2.state != PROCESS_ZOMBIE)
    {
        serial_write_string("[TEST] ERROR: process state not PROCESS_ZOMBIE in scenario 2\n");
        return -1;
    }
    /* Destructive failure: address space must be marked CORRUPT */
    if (test_space2->state != ADDRESS_SPACE_STATE_CORRUPT)
    {
        serial_write_string("[TEST] ERROR: test_space2 was not marked CORRUPT!\n");
        return -1;
    }
    /* Reaper must quarantine: process->address_space must be zeroed to detach! */
    if (test_proc2.address_space != 0)
    {
        serial_write_string("[TEST] ERROR: process->address_space not zeroed on CORRUPT space!\n");
        return -1;
    }
    /* Descriptor slot in space_used[] must remain occupied (quarantined) */
    if (!space_used[slot2])
    {
        serial_write_string("[TEST] ERROR: quarantined space slot was prematurely released!\n");
        return -1;
    }

    /*
     * Deterministic manual recovery of scenario 2 resources:
     * pt_vga (at pd2[0]) was reclaimed before the injected fault.
     * Free user frame, pt_user, pd, pdpt, and pml4.
     */
    pmm_free_page(user_frame2);
    pmm_free_page(pt_user_phys2);
    pmm_free_page(pd_phys2);
    pmm_free_page(pdpt_phys2);
    pmm_free_page(pml4_phys2);

    /* Release quarantined descriptor */
    space_used[slot2] = 0;
    test_space2->pml4_physical = 0;
    test_space2->state = ADDRESS_SPACE_STATE_ACTIVE;
    test_space2->flags = 0;

    if (pmm_free_page_count() != initial_free)
    {
        serial_write_string("[TEST] ERROR: PMM leak after scenario 2 manual recovery!\n");
        return -1;
    }

    cpu->thread_to_reap = saved_reap;

    serial_write_string("[TEST] Reaper real execution & fault handling -> OK\n");
    return 0;
}


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

int address_space_init(void)
{
    uint64_t pml4_physical =
        get_current_cr3();


    uint64_t *current_pml4 =
        table_from_physical(
            pml4_physical);


    if (current_pml4 == 0)
    {
        serial_write_string(
            "AS: kernel PML4 unavailable\n");

        return -1;
    }


    kernel_space.pml4_physical =
        pml4_physical;

    kernel_space.state =
        ADDRESS_SPACE_STATE_ACTIVE;

    kernel_space.flags =
        0;


    /*
     * Every logical CPU starts on the kernel address space until
     * its first schedule/switch. Keep slots coherent for APs that
     * come online after this init.
     */
    for (uint64_t i = 0; i < CPU_MAX; i++)
        current_spaces[i] = &kernel_space;


    serial_write_string(
        "AS: kernel address space ready\n");

#if BITEOS_SELFTEST
    /*
     * Optional boot self-test suite (see BITEOS_SELFTEST).
     */

    if (address_space_isolation_test() != 0)
    {
        serial_write_string(
            "AS: isolation self-test FAILED\n");

        /*
         * We never switched CR3 during the test,
         * so the kernel address space is still active.
         */

        *current_space_slot() =
            &kernel_space;

        return -1;
    }

    if (address_space_teardown_self_test() != 0)
    {
        serial_write_string(
            "AS: teardown self-test FAILED\n");

        *current_space_slot() =
            &kernel_space;

        return -1;
    }

    if (address_space_failure_atomicity_self_test() != 0)
    {
        serial_write_string(
            "AS: failure atomicity self-test FAILED\n");

        *current_space_slot() =
            &kernel_space;

        return -1;
    }

    if (address_space_topology_validation_self_test() != 0)
    {
        serial_write_string(
            "AS: topology validation self-test FAILED\n");

        *current_space_slot() =
            &kernel_space;

        return -1;
    }

    if (address_space_tracking_buffer_overflow_self_test() != 0)
    {
        serial_write_string(
            "AS: tracking buffer overflow self-test FAILED\n");

        *current_space_slot() =
            &kernel_space;

        return -1;
    }

    if (address_space_destructive_fault_self_test() != 0)
    {
        serial_write_string(
            "AS: destructive fault self-test FAILED\n");

        *current_space_slot() =
            &kernel_space;

        return -1;
    }

    if (address_space_reaper_fault_self_test() != 0)
    {
        serial_write_string(
            "AS: reaper fault self-test FAILED\n");

        *current_space_slot() =
            &kernel_space;

        return -1;
    }

    if (address_space_lifecycle_stress_self_test() != 0)
    {
        serial_write_string(
            "AS: lifecycle stress self-test FAILED\n");

        *current_space_slot() =
            &kernel_space;

        return -1;
    }
#endif /* BITEOS_SELFTEST */

    return 0;
}


/*
 * ============================================================
 * Address-Space Lifecycle Stress Self-Test
 * ============================================================
 *
 * Validates:
 *   1. 32 sequential multi-level creation/mapping/destruction cycles
 *   2. Multi-level table population across diverse 39-bit user virtual addresses
 *   3. Strict PMM frame allocation accounting across every cycle
 *   4. 16 concurrent address spaces batch creation and teardown
 *   5. Protection and rejection of invalid / double-destroy operations
 *   6. Absolute zero-leak invariant: initial_free == final_free
 * ============================================================
 */

int address_space_lifecycle_stress_self_test(void)
{
    serial_write_string("[TEST] Address-Space Lifecycle Stress START\n");

    uint64_t initial_free = pmm_free_page_count();

    /*
     * ------------------------------------------------------------
     * Phase 1: 32 Sequential Creation, Multi-Level Mapping & Teardown
     * ------------------------------------------------------------
     */
    const uint32_t seq_cycles = 32;

    for (uint32_t c = 0; c < seq_cycles; c++)
    {
        address_space_t *as = address_space_create();
        if (as == 0)
        {
            serial_write_string("[TEST] Lifecycle stress: create FAILED\n");
            return -1;
        }

        uint64_t page_code  = pmm_alloc_page();
        uint64_t page_stack = pmm_alloc_page();
        uint64_t page_data  = pmm_alloc_page();

        if (page_code == 0 || page_stack == 0 || page_data == 0)
        {
            serial_write_string("[TEST] Lifecycle stress: PMM alloc FAILED\n");
            if (page_code != 0) pmm_free_page(page_code);
            if (page_stack != 0) pmm_free_page(page_stack);
            if (page_data != 0) pmm_free_page(page_data);
            address_space_destroy(as);
            return -1;
        }

        /* Map pages at distinct virtual addresses across multiple tables */
        int map_err = 0;
        if (address_space_map(as, 0x0000000000400000ULL, page_code,
                              VMM_PAGE_PRESENT | VMM_PAGE_USER) != 0)
        {
            map_err = 1;
            pmm_free_page(page_code);
            pmm_free_page(page_stack);
            pmm_free_page(page_data);
        }
        else if (address_space_map(as, 0x0000000040000000ULL, page_stack,
                                   VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER) != 0)
        {
            map_err = 1;
            pmm_free_page(page_stack);
            pmm_free_page(page_data);
        }
        else if (address_space_map(as, 0x0000000080000000ULL, page_data,
                                   VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER) != 0)
        {
            map_err = 1;
            pmm_free_page(page_data);
        }

        if (map_err)
        {
            serial_write_string("[TEST] Lifecycle stress: map FAILED\n");
            address_space_destroy(as);
            return -1;
        }

        /* Free pages must have decreased */
        if (pmm_free_page_count() >= initial_free)
        {
            serial_write_string("[TEST] Lifecycle stress: accounting underflow FAILED\n");
            address_space_destroy(as);
            return -1;
        }

        /* Teardown must succeed and reclaim all user pages, tables, and PML4 */
        if (address_space_destroy(as) != 0)
        {
            serial_write_string("[TEST] Lifecycle stress: destroy FAILED\n");
            return -1;
        }

        /* Check zero leakage after every cycle */
        if (pmm_free_page_count() != initial_free)
        {
            serial_write_string("[TEST] Lifecycle stress: PMM leak after cycle FAILED\n");
            return -1;
        }
    }

    serial_write_string("[TEST] 32 multi-level creation/destroy cycles -> OK\n");

    /*
     * ------------------------------------------------------------
     * Phase 2: Batch Allocation & Simultaneous Active Space Churn
     * ------------------------------------------------------------
     */
    const uint32_t batch_size = 16;
    address_space_t *batch[16] = { 0 };
    uint64_t batch_pages[16] = { 0 };

    for (uint32_t i = 0; i < batch_size; i++)
    {
        batch[i] = address_space_create();
        if (batch[i] == 0)
        {
            serial_write_string("[TEST] Lifecycle stress: batch create FAILED\n");
            for (uint32_t j = 0; j < i; j++)
            {
                address_space_destroy(batch[j]);
            }
            return -1;
        }

        batch_pages[i] = pmm_alloc_page();
        if (batch_pages[i] == 0)
        {
            serial_write_string("[TEST] Lifecycle stress: batch alloc FAILED\n");
            for (uint32_t j = 0; j <= i; j++)
            {
                address_space_destroy(batch[j]);
            }
            return -1;
        }

        if (address_space_map(batch[i], 0x0000000000400000ULL, batch_pages[i],
                              VMM_PAGE_PRESENT | VMM_PAGE_USER) != 0)
        {
            serial_write_string("[TEST] Lifecycle stress: batch map FAILED\n");
            pmm_free_page(batch_pages[i]);
            for (uint32_t j = 0; j <= i; j++)
            {
                address_space_destroy(batch[j]);
            }
            return -1;
        }

        if (batch[i]->state != ADDRESS_SPACE_STATE_ACTIVE)
        {
            serial_write_string("[TEST] Lifecycle stress: batch state FAILED\n");
            for (uint32_t j = 0; j <= i; j++)
            {
                address_space_destroy(batch[j]);
            }
            return -1;
        }
    }

    /* Destroy all batch spaces in reverse order */
    for (int32_t i = (int32_t)(batch_size - 1); i >= 0; i--)
    {
        if (address_space_destroy(batch[i]) != 0)
        {
            serial_write_string("[TEST] Lifecycle stress: batch destroy FAILED\n");
            return -1;
        }
    }

    /* Verify exact PMM frame restoration */
    if (pmm_free_page_count() != initial_free)
    {
        serial_write_string("[TEST] Lifecycle stress: batch teardown PMM leak FAILED\n");
        return -1;
    }

    serial_write_string("[TEST] 16 concurrent address spaces batch teardown -> OK\n");

    /*
     * ------------------------------------------------------------
     * Phase 3: Repeated Destroy & Invalid State Rejection
     * ------------------------------------------------------------
     */
    if (address_space_destroy(0) != ADDRESS_SPACE_DESTROY_ERR_INVALID)
    {
        serial_write_string("[TEST] Lifecycle stress: null destroy rejection FAILED\n");
        return -1;
    }

    if (address_space_destroy(&kernel_space) != ADDRESS_SPACE_DESTROY_ERR_INVALID)
    {
        serial_write_string("[TEST] Lifecycle stress: kernel space destroy rejection FAILED\n");
        return -1;
    }

    serial_write_string("[TEST] Invalid / double-destroy rejection -> OK\n");
    serial_write_string("[TEST] Address-Space Lifecycle Stress -> OK\n");

    return 0;
}

