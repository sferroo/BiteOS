#ifndef VMM_H
#define VMM_H

#include <stdint.h>


/*
 * ============================================================
 * Page table flags
 * ============================================================
 */

#define VMM_PAGE_PRESENT   0x001ULL
#define VMM_PAGE_WRITABLE  0x002ULL
#define VMM_PAGE_USER      0x004ULL
#define VMM_PAGE_PWT        0x008ULL
#define VMM_PAGE_PCD        0x010ULL
#define VMM_PAGE_ACCESSED  0x020ULL
#define VMM_PAGE_DIRTY     0x040ULL
#define VMM_PAGE_LARGE     0x080ULL
#define VMM_PAGE_NX        (1ULL << 63)


/*
 * ============================================================
 * x86-64 page sizes
 * ============================================================
 */

#define VMM_PAGE_SIZE_4K   0x1000ULL
#define VMM_PAGE_SIZE_2M   0x200000ULL
#define VMM_PAGE_SIZE_1G   0x40000000ULL


/*
 * ============================================================
 * Physical address mask
 * ============================================================
 */

#define VMM_PAGE_ADDRESS_MASK \
    0x000FFFFFFFFFF000ULL


/*
 * ============================================================
 * Direct Physical Map
 * ============================================================
 */

#define VMM_DIRECT_MAP_BASE \
    0xFFFF800000000000ULL

#define VMM_DIRECT_MAP_SIZE \
    (4ULL * 1024ULL * 1024ULL * 1024ULL)


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

int vmm_init(void);


/*
 * ============================================================
 * Current / active address space
 * ============================================================
 */

int vmm_map_page(
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
);

int vmm_unmap_page(
    uint64_t virtual_address
);


/*
 * Kernel stacks are higher-half mappings shared by every
 * process address space.
 */
int vmm_map_kernel_page(
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
);

/*
 * Unmaps a shared higher-half kernel page.
 * Performs ACK'd inter-CPU INVLPG shootdown (closes 5fa6a55).
 */
int vmm_unmap_kernel_page(
    uint64_t virtual_address
);

int vmm_share_kernel_mapping(
    uint64_t pml4_physical,
    uint64_t virtual_address
);

/*
 * Copy higher-half PML4 entries (256-511) from the kernel
 * page tables into a newly allocated process PML4.
 * Must run under vmm_lock so concurrent kernel map/unmap
 * cannot tear the shared slot pointers.
 */
int vmm_copy_kernel_higher_half(
    uint64_t dest_pml4_physical
);

uint64_t vmm_virt_to_phys(
    uint64_t virtual_address
);


/*
 * ============================================================
 * Explicit address-space operations
 * ============================================================
 */

int vmm_map_page_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
);

int vmm_unmap_page_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address
);

uint64_t vmm_virt_to_phys_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address
);


/*
 * ============================================================
 * Direct map
 * ============================================================
 */

void *vmm_phys_to_virt(
    uint64_t physical_address
);

uint64_t vmm_virt_to_phys_direct(
    uint64_t virtual_address
);


/*
 * ============================================================
 * Page flags inspection
 * ============================================================
 */

uint64_t vmm_get_page_flags_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address
);

int is_canonical_address(
    uint64_t address
);

#endif

