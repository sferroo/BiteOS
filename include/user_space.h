#ifndef USER_SPACE_H
#define USER_SPACE_H

#include <stdint.h>

#include "vmm.h"
#include "address_space.h"


/*
 * ============================================================
 * User Space Layout
 * ============================================================
 */

/*
 * User code:
 *
 * 0x00400000
 */
#define USER_CODE_BASE \
    0x0000000000400000ULL


/*
 * User stack:
 *
 * 0x00800000
 */
#define USER_STACK_BASE \
    0x0000000000800000ULL


#define USER_PAGE_SIZE \
    0x1000ULL


/*
 * ============================================================
 * User page permissions
 * ============================================================
 *
 * Code:
 *
 * PRESENT
 * USER
 * executable
 * read-only
 */

#define USER_CODE_FLAGS \
    (VMM_PAGE_PRESENT | \
     VMM_PAGE_USER)


/*
 * Stack:
 *
 * PRESENT
 * USER
 * WRITABLE
 * NX
 */

#define USER_STACK_FLAGS \
    (VMM_PAGE_PRESENT | \
     VMM_PAGE_WRITABLE | \
     VMM_PAGE_USER | \
     VMM_PAGE_NX)


/*
 * ============================================================
 * User Space descriptor
 * ============================================================
 */

typedef struct
{
    uint64_t code_physical;
    uint64_t stack_physical;

    uint64_t code_virtual;
    uint64_t stack_virtual;

} user_space_t;


/*
 * ============================================================
 * API
 * ============================================================
 */

int user_space_create(
    address_space_t *address_space,
    user_space_t *user
);


int user_space_destroy(
    address_space_t *address_space,
    user_space_t *user
);


int user_space_self_test(void);


#endif