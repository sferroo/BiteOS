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

/*
 * Return the flags of the page mapped at virtual_address
 * inside the specified address space.
 *
 * Returns 0 if the page is not mapped.
 */
uint64_t vmm_get_page_flags_in_space(
    uint64_t pml4_physical,
    uint64_t virtual_address
);

#endif