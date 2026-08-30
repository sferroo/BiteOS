#include <stdint.h>

#include "user_space.h"
#include "address_space.h"
#include "vmm.h"
#include "pmm.h"
#include "serial.h"


/*
 * ============================================================
 * clear_user_space
 * ============================================================
 */

static void clear_user_space(
    user_space_t *user
)
{
    if (user == 0)
        return;


    user->code_physical = 0;
    user->stack_physical = 0;

    user->code_virtual = 0;
    user->stack_virtual = 0;
}


/*
 * ============================================================
 * user_space_create
 * ============================================================
 */

int user_space_create(
    address_space_t *address_space,
    user_space_t *user
)
{
    if (address_space == 0 ||
        user == 0)
    {
        return -1;
    }


    clear_user_space(user);


    /*
     * --------------------------------------------------------
     * Virtual addresses
     * --------------------------------------------------------
     */

    user->code_virtual =
        USER_CODE_BASE;

    user->stack_virtual =
        USER_STACK_BASE;


    /*
     * --------------------------------------------------------
     * Allocate code page
     * --------------------------------------------------------
     */

    user->code_physical =
        pmm_alloc_page();

    if (user->code_physical == 0)
    {
        serial_write_string(
            "USER: code allocation FAILED\n"
        );

        clear_user_space(user);

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Allocate stack page
     * --------------------------------------------------------
     */

    user->stack_physical =
        pmm_alloc_page();

    if (user->stack_physical == 0)
    {
        serial_write_string(
            "USER: stack allocation FAILED\n"
        );

        pmm_free_page(
            user->code_physical
        );

        clear_user_space(user);

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Map user code
     * --------------------------------------------------------
     */

    if (address_space_map(
            address_space,
            user->code_virtual,
            user->code_physical,
            USER_CODE_FLAGS
        ) != 0)
    {
        serial_write_string(
            "USER: code mapping FAILED\n"
        );

        pmm_free_page(
            user->code_physical
        );

        pmm_free_page(
            user->stack_physical
        );

        clear_user_space(user);

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Map user stack
     * --------------------------------------------------------
     */

    if (address_space_map(
            address_space,
            user->stack_virtual,
            user->stack_physical,
            USER_STACK_FLAGS
        ) != 0)
    {
        serial_write_string(
            "USER: stack mapping FAILED\n"
        );


        address_space_unmap(
            address_space,
            user->code_virtual
        );


        pmm_free_page(
            user->code_physical
        );

        pmm_free_page(
            user->stack_physical
        );


        clear_user_space(user);

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Initialize code page
     * --------------------------------------------------------
     *
     * Infinite loop:
     *
     *     jmp .
     *
     * opcode:
     *
     *     EB FE
     *
     * We do NOT execute it yet.
     */

    volatile uint8_t *code =
        (volatile uint8_t *)
        vmm_phys_to_virt(
            user->code_physical
        );


    if (code == 0)
    {
        serial_write_string(
            "USER: code Direct Map FAILED\n"
        );


        address_space_unmap(
            address_space,
            user->stack_virtual
        );

        address_space_unmap(
            address_space,
            user->code_virtual
        );


        pmm_free_page(
            user->code_physical
        );

        pmm_free_page(
            user->stack_physical
        );


        clear_user_space(user);

        return -1;
    }


    code[0] = 0xEB;
    code[1] = 0xFE;


    /*
     * --------------------------------------------------------
     * Clear stack
     * --------------------------------------------------------
     */

    volatile uint64_t *stack =
        (volatile uint64_t *)
        vmm_phys_to_virt(
            user->stack_physical
        );


    if (stack == 0)
    {
        serial_write_string(
            "USER: stack Direct Map FAILED\n"
        );


        address_space_unmap(
            address_space,
            user->stack_virtual
        );

        address_space_unmap(
            address_space,
            user->code_virtual
        );


        pmm_free_page(
            user->code_physical
        );

        pmm_free_page(
            user->stack_physical
        );


        clear_user_space(user);

        return -1;
    }


    for (uint64_t i = 0;
         i < 512;
         i++)
    {
        stack[i] = 0;
    }


    /*
     * --------------------------------------------------------
     * Success
     * --------------------------------------------------------
     */

    serial_write_string(
        "USER: code mapped\n"
    );

    serial_write_string(
        "USER: stack mapped\n"
    );


    return 0;
}


/*
 * ============================================================
 * user_space_destroy
 * ============================================================
 */

int user_space_destroy(
    address_space_t *address_space,
    user_space_t *user
)
{
    if (address_space == 0 ||
        user == 0)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * Unmap stack
     * --------------------------------------------------------
     */

    if (user->stack_virtual != 0)
    {
        if (address_space_unmap(
                address_space,
                user->stack_virtual
            ) != 0)
        {
            serial_write_string(
                "USER: stack unmap FAILED\n"
            );

            return -1;
        }
    }


    /*
     * --------------------------------------------------------
     * Unmap code
     * --------------------------------------------------------
     */

    if (user->code_virtual != 0)
    {
        if (address_space_unmap(
                address_space,
                user->code_virtual
            ) != 0)
        {
            serial_write_string(
                "USER: code unmap FAILED\n"
            );

            return -1;
        }
    }


    /*
     * --------------------------------------------------------
     * Free stack
     * --------------------------------------------------------
     */

    if (user->stack_physical != 0)
    {
        if (pmm_free_page(
                user->stack_physical
            ) != 0)
        {
            serial_write_string(
                "USER: stack free FAILED\n"
            );

            return -1;
        }
    }


    /*
     * --------------------------------------------------------
     * Free code
     * --------------------------------------------------------
     */

    if (user->code_physical != 0)
    {
        if (pmm_free_page(
                user->code_physical
            ) != 0)
        {
            serial_write_string(
                "USER: code free FAILED\n"
            );

            return -1;
        }
    }


    clear_user_space(user);


    return 0;
}


/*
 * ============================================================
 * user_space_self_test
 * ============================================================
 */

int user_space_self_test(void)
{
    serial_write_string(
        "USER: self-test\n"
    );


    /*
     * --------------------------------------------------------
     * Create address space
     * --------------------------------------------------------
     */

    address_space_t *space =
        address_space_create();


    if (space == 0)
    {
        serial_write_string(
            "USER: address space FAILED\n"
        );

        return -1;
    }


    user_space_t user;

    clear_user_space(
        &user
    );


    /*
     * --------------------------------------------------------
     * Create user memory
     * --------------------------------------------------------
     */

    if (user_space_create(
            space,
            &user
        ) != 0)
    {
        serial_write_string(
            "USER: creation FAILED\n"
        );


        address_space_destroy(
            space
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Physical isolation
     * --------------------------------------------------------
     */

    if (user.code_physical == 0 ||
        user.stack_physical == 0)
    {
        serial_write_string(
            "USER: physical allocation FAILED\n"
        );

        goto failure;
    }


    if (user.code_physical ==
        user.stack_physical)
    {
        serial_write_string(
            "USER: physical isolation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "USER: physical isolation -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Code translation
     * --------------------------------------------------------
     */

    uint64_t code_translation =
        vmm_virt_to_phys_in_space(
            space->pml4_physical,
            USER_CODE_BASE
        );


    if (code_translation !=
        user.code_physical)
    {
        serial_write_string(
            "USER: code translation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "USER: code translation -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Stack translation
     * --------------------------------------------------------
     */

    uint64_t stack_translation =
        vmm_virt_to_phys_in_space(
            space->pml4_physical,
            USER_STACK_BASE
        );


    if (stack_translation !=
        user.stack_physical)
    {
        serial_write_string(
            "USER: stack translation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "USER: stack translation -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Code permissions
     * --------------------------------------------------------
     */

    uint64_t code_flags =
        vmm_get_page_flags_in_space(
            space->pml4_physical,
            USER_CODE_BASE
        );


    if (!(code_flags &
          VMM_PAGE_PRESENT))
    {
        serial_write_string(
            "USER: code PRESENT FAILED\n"
        );

        goto failure;
    }


    if (!(code_flags &
          VMM_PAGE_USER))
    {
        serial_write_string(
            "USER: code USER FAILED\n"
        );

        goto failure;
    }


    if (code_flags &
        VMM_PAGE_WRITABLE)
    {
        serial_write_string(
            "USER: code WRITE protection FAILED\n"
        );

        goto failure;
    }


    if (code_flags &
        VMM_PAGE_NX)
    {
        serial_write_string(
            "USER: code EXECUTE permission FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "USER: code permissions -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Stack permissions
     * --------------------------------------------------------
     */

    uint64_t stack_flags =
        vmm_get_page_flags_in_space(
            space->pml4_physical,
            USER_STACK_BASE
        );


    if (!(stack_flags &
          VMM_PAGE_PRESENT))
    {
        serial_write_string(
            "USER: stack PRESENT FAILED\n"
        );

        goto failure;
    }


    if (!(stack_flags &
          VMM_PAGE_USER))
    {
        serial_write_string(
            "USER: stack USER FAILED\n"
        );

        goto failure;
    }


    if (!(stack_flags &
          VMM_PAGE_WRITABLE))
    {
        serial_write_string(
            "USER: stack WRITE permission FAILED\n"
        );

        goto failure;
    }


    if (!(stack_flags &
          VMM_PAGE_NX))
    {
        serial_write_string(
            "USER: stack NX protection FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "USER: stack permissions -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Verify code contents
     * --------------------------------------------------------
     */

    volatile uint8_t *code =
        (volatile uint8_t *)
        vmm_phys_to_virt(
            user.code_physical
        );


    if (code == 0 ||
        code[0] != 0xEB ||
        code[1] != 0xFE)
    {
        serial_write_string(
            "USER: code contents FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "USER: code contents -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Verify stack
     * --------------------------------------------------------
     */

    volatile uint64_t *stack =
        (volatile uint64_t *)
        vmm_phys_to_virt(
            user.stack_physical
        );


    if (stack == 0 ||
        stack[0] != 0)
    {
        serial_write_string(
            "USER: stack contents FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "USER: stack contents -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Cleanup
     * --------------------------------------------------------
     */

    if (user_space_destroy(
            space,
            &user
        ) != 0)
    {
        serial_write_string(
            "USER: cleanup FAILED\n"
        );


        address_space_destroy(
            space
        );

        return -1;
    }


    if (address_space_destroy(
            space
        ) != 0)
    {
        serial_write_string(
            "USER: address space destroy FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "USER: cleanup -> OK\n"
    );


    serial_write_string(
        "USER: self-test OK\n"
    );


    return 0;


/*
 * ============================================================
 * Failure
 * ============================================================
 */

failure:

    user_space_destroy(
        space,
        &user
    );


    address_space_destroy(
        space
    );


    serial_write_string(
        "USER: self-test FAILED\n"
    );


    return -1;
}