#ifndef ADDRESS_SPACE_H
#define ADDRESS_SPACE_H

#include <stdint.h>


/*
 * ============================================================
 * Address Space
 * ============================================================
 */

#define ADDRESS_SPACE_STATE_ACTIVE   0
#define ADDRESS_SPACE_STATE_TEARDOWN 1
#define ADDRESS_SPACE_STATE_CORRUPT  2

typedef struct
{
    uint64_t pml4_physical;
    uint32_t state;
    uint32_t flags;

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

#define ADDRESS_SPACE_DESTROY_OK             0
#define ADDRESS_SPACE_DESTROY_ERR_PREVALID  -1  /* Pre-validation rejected, space remains ACTIVE */
#define ADDRESS_SPACE_DESTROY_ERR_CORRUPT   -2  /* Destructive failure, space marked CORRUPT */
#define ADDRESS_SPACE_DESTROY_ERR_BUSY_CR3  -3  /* Active on any online CPU */
#define ADDRESS_SPACE_DESTROY_ERR_INVALID   -4  /* Null, kernel space, or invalid descriptor */

address_space_t *address_space_create(void);

int address_space_destroy(
    address_space_t *space
);

int address_space_reclaim_user(
    address_space_t *space
);

int address_space_validate_user(
    address_space_t *space
);

int address_space_teardown_self_test(
    void
);

int address_space_failure_atomicity_self_test(
    void
);

int address_space_topology_validation_self_test(
    void
);

int address_space_tracking_buffer_overflow_self_test(
    void
);

int address_space_destructive_fault_self_test(
    void
);

int address_space_reaper_fault_self_test(
    void
);

int address_space_lifecycle_stress_self_test(
    void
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
 * Record the address space now active on this CPU after a CR3
 * switch performed outside address_space_switch() (scheduler).
 */
void address_space_set_current(
    address_space_t *space
);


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
