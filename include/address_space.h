#ifndef ADDRESS_SPACE_H
#define ADDRESS_SPACE_H

#include <stdint.h>


/*
 * ============================================================
 * Address Space
 * ============================================================
 */

typedef struct
{
    uint64_t pml4_physical;

} address_space_t;


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

int address_space_init(void);


/*
 * ============================================================
 * Creation / destruction
 * ============================================================
 */

address_space_t *address_space_create(void);

int address_space_destroy(
    address_space_t *space
);


/*
 * ============================================================
 * Address-space switching
 * ============================================================
 *
 * WARNING:
 *
 * This changes CR3.
 *
 * The target address space must contain every mapping required
 * by the currently executing kernel.
 *
 * ============================================================
 */

int address_space_switch(
    address_space_t *space
);


/*
 * ============================================================
 * Current address space
 * ============================================================
 */

address_space_t *address_space_current(void);


/*
 * ============================================================
 * Mapping
 * ============================================================
 */

int address_space_map(
    address_space_t *space,
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
);

int address_space_unmap(
    address_space_t *space,
    uint64_t virtual_address
);


/*
 * Share the higher-half PML4 slot containing virtual_address
 * with all existing process address spaces.
 */
int address_space_share_kernel_mapping(
    uint64_t virtual_address
);

#endif
