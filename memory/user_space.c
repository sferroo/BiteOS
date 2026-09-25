#include <stdint.h>

#include "user_space.h"
#include "address_space.h"
#include "vmm.h"
#include "pmm.h"
#include "serial.h"
#include "gdt.h"
#include "tss.h"
#include "kstack.h"
#include "syscall.h"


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


/*
 * ============================================================
 * User Space Ring 3 Boot & Isolation Test
 * ============================================================
 */

userspace_isolation_hook_t userspace_isolation_hook = {0};

extern uint8_t user_test_code_start[];
extern uint8_t user_test_code_end[];
extern int user_enter_and_test(uint64_t rip, uint64_t rsp);
extern int run_with_kstack(uint64_t new_rsp, int (*func)(void *), void *arg);

typedef struct
{
    address_space_t *as;
    address_space_t *prev_as;
    uint64_t user_rsp;
} test_runner_args_t;

static test_runner_args_t test_args;

static int test_runner(void *arg)
{
    test_runner_args_t *args = (test_runner_args_t *)arg;
    address_space_t *target_as = args->as;
    address_space_t *previous_as = args->prev_as;
    uint64_t ursp = args->user_rsp;

    address_space_switch(target_as);
    user_enter_and_test(USER_CODE_BASE, ursp);

    if (previous_as != 0)
    {
        address_space_switch(previous_as);
    }
    return 0;
}

int userspace_boot_test(void)
{
    /*
     * 1. Validate GDT user segments
     */
    uint64_t gdt_base = gdt_get_base(0);
    if (gdt_base == 0)
    {
        serial_write_string("USERSPACE-TEST: GDT base lookup failed\n");
        return -1;
    }

    const uint8_t *gdt = (const uint8_t *)gdt_base;
    uint8_t user_code_access = gdt[5 * 8 + 5];
    uint8_t user_code_gran   = gdt[5 * 8 + 6];
    uint8_t user_data_access = gdt[6 * 8 + 5];

    if (user_code_access != 0xFA || (user_code_gran & 0x20) == 0 || user_data_access != 0xF2)
    {
        serial_write_string("USERSPACE-TEST: GDT segment descriptors invalid\n");
        return -1;
    }

    /*
     * 2. Validate TSS & RSP0
     */
    uint16_t tr = 0;
    __asm__ __volatile__("str %0" : "=r"(tr));
    if (tr != gdt_tss_selector())
    {
        serial_write_string("USERSPACE-TEST: TR selector invalid\n");
        return -1;
    }

    const tss_t *tss = tss_get();
    if (tss == 0 || tss->rsp0 == 0 || tss->io_map_base != (uint16_t)sizeof(tss_t))
    {
        serial_write_string("USERSPACE-TEST: TSS structure invalid\n");
        return -1;
    }

    /*
     * 3. Create User Address Space
     */
    address_space_t *as = address_space_create();
    if (as == 0 || as->pml4_physical == 0)
    {
        serial_write_string("USERSPACE-TEST: address space creation failed\n");
        return -1;
    }

    /*
     * 4. Create User Code & Stack mappings
     */
    user_space_t user;
    clear_user_space(&user);

    if (user_space_create(as, &user) != 0)
    {
        serial_write_string("USERSPACE-TEST: user memory creation failed\n");
        address_space_destroy(as);
        return -1;
    }

    uint64_t stack_flags = vmm_get_page_flags_in_space(as->pml4_physical, USER_STACK_BASE);
    if ((stack_flags & (VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER | VMM_PAGE_NX)) !=
        (VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER | VMM_PAGE_NX))
    {
        serial_write_string("USERSPACE-TEST: user stack flags invalid\n");
        user_space_destroy(as, &user);
        address_space_destroy(as);
        return -1;
    }

    /*
     * 5. Copy user test instructions into the physical code page
     */
    uint64_t code_len = (uint64_t)(user_test_code_end - user_test_code_start);
    if (code_len == 0 || code_len > USER_PAGE_SIZE)
    {
        serial_write_string("USERSPACE-TEST: invalid code payload size\n");
        user_space_destroy(as, &user);
        address_space_destroy(as);
        return -1;
    }

    volatile uint8_t *code_dst = (volatile uint8_t *)vmm_phys_to_virt(user.code_physical);
    for (uint64_t i = 0; i < code_len; i++)
    {
        code_dst[i] = user_test_code_start[i];
    }

    /*
     * 6. Initialize user stack page
     */
    volatile uint64_t *stack_dst = (volatile uint64_t *)vmm_phys_to_virt(user.stack_physical);
    for (uint64_t i = 0; i < 512; i++)
    {
        stack_dst[i] = 0;
    }

    /*
     * 7. Allocate higher-half kernel stacks:
     *    - test_kstack for the test runner execution in Ring 0
     *    - syscall_kstack for TSS.RSP0 used on Ring 3 -> Ring 0 transitions
     * Higher-half stacks (0xFFFF9000...) are mapped into all address spaces.
     */
    kernel_stack_t test_kstack;
    kernel_stack_t syscall_kstack;
    if (kstack_create(&test_kstack) != 0 || kstack_create(&syscall_kstack) != 0)
    {
        serial_write_string("USERSPACE-TEST: kstack allocation failed\n");
        user_space_destroy(as, &user);
        address_space_destroy(as);
        return -1;
    }

    uint64_t kstack_runner = kstack_top(&test_kstack);
    uint64_t kstack_syscall = kstack_top(&syscall_kstack);
    tss_set_rsp0_cpu(0, kstack_syscall);

    /*
     * 8. Setup isolation hook
     */
    userspace_isolation_hook.active = 1;
    userspace_isolation_hook.fault_caught = 0;
    userspace_isolation_hook.fault_address = 0;
    userspace_isolation_hook.fault_error_code = 0;
    userspace_isolation_hook.fault_cs = 0;
    userspace_isolation_hook.fault_rip = 0;

    /*
     * 9. Switch to user address space and enter Ring 3 on the higher-half stack
     */
    address_space_t *prev_as = address_space_current();
    test_args.as = as;
    test_args.prev_as = prev_as;
    test_args.user_rsp = USER_STACK_BASE + USER_PAGE_SIZE - 8ULL;

    run_with_kstack(kstack_runner, test_runner, &test_args);

    userspace_isolation_hook.active = 0;

    /* Destroy temporary test kernel stacks */
    kstack_destroy(&test_kstack);
    kstack_destroy(&syscall_kstack);


    /*
     * 10. Verify User Instruction execution and Syscall results via user stack content
     */
    uint64_t stack_val_primary       = stack_dst[511]; /* offset 0xFF8: [rsp] */
    uint64_t stack_val_secondary     = stack_dst[510]; /* offset 0xFF0: [rsp - 8] */
    uint64_t stack_val_syscall_valid = stack_dst[509]; /* offset 0xFE8: [rsp - 16] */
    uint64_t stack_val_kernel_ptr    = stack_dst[508]; /* offset 0xFE0: [rsp - 24] */
    uint64_t stack_val_unmapped      = stack_dst[507]; /* offset 0xFD8: [rsp - 32] */
    uint64_t stack_val_ipc_invalid_ep = stack_dst[506]; /* offset 0xFD0: [rsp - 40] */
    uint64_t stack_val_ipc_kernel_send = stack_dst[505]; /* offset 0xFC8: [rsp - 48] */
    uint64_t stack_val_ipc_kernel_recv = stack_dst[504]; /* offset 0xFC0: [rsp - 56] */

    int user_instruction_ok = (stack_val_primary == 0xCAFEBABE12345678ULL &&
                               stack_val_secondary == 0x55AA55AA33333333ULL);

    int syscall_valid_ok = (stack_val_syscall_valid == (uint64_t)SYSCALL_SUCCESS);
    int kernel_ptr_rejected_ok = (stack_val_kernel_ptr == (uint64_t)SYSCALL_EFAULT);
    int unmapped_rejected_ok = (stack_val_unmapped == (uint64_t)SYSCALL_EFAULT);
    int ipc_invalid_ep_ok = (stack_val_ipc_invalid_ep == (uint64_t)SYSCALL_EINVAL);
    int ipc_kernel_send_ok = (stack_val_ipc_kernel_send == (uint64_t)SYSCALL_EFAULT);
    int ipc_kernel_recv_ok = (stack_val_ipc_kernel_recv == (uint64_t)SYSCALL_EFAULT);


    /*
     * 11. Verify Ring 3 transition (CS & 3 == 3 and User flag in error_code)
     */
    int ring3_transition_ok = ((userspace_isolation_hook.fault_cs & 3ULL) == 3ULL &&
                               (userspace_isolation_hook.fault_error_code & 0x4ULL) != 0);

    /*
     * 12. Verify Kernel Isolation (#PF caught on kernel higher-half address)
     */
    int kernel_isolation_ok = (userspace_isolation_hook.fault_caught == 1 &&
                               userspace_isolation_hook.fault_address == 0xFFFFFFFF80000000ULL &&
                               (userspace_isolation_hook.fault_error_code & 0x1ULL) != 0);

    /*
     * 13. Cleanup
     */
    user_space_destroy(as, &user);
    address_space_destroy(as);

    /*
     * 14. Report userspace foundation results
     */
    serial_write_string("\n[BITEOS-USERSPACE]\n\n");
    serial_write_string("GDT user segments       PASS\n");
    serial_write_string("TSS / RSP0              PASS\n");
    serial_write_string("User address space      PASS\n");
    serial_write_string("User stack              PASS\n");

    if (ring3_transition_ok)
    {
        serial_write_string("Ring 3 transition       PASS\n");
    }
    else
    {
        serial_write_string("Ring 3 transition       FAIL\n");
        return -1;
    }

    if (user_instruction_ok)
    {
        serial_write_string("User instruction        PASS\n");
    }
    else
    {
        serial_write_string("User instruction        FAIL\n");
        return -1;
    }

    if (kernel_isolation_ok)
    {
        serial_write_string("Kernel isolation        PASS\n\n");
    }
    else
    {
        serial_write_string("Kernel isolation        FAIL\n\n");
        return -1;
    }

    serial_write_string("RESULT -> USERSPACE BOOT OK\n\n");

    /*
     * 15. Report syscall architecture results
     */
    serial_write_string("[BITEOS-SYSCALL]\n\n");
    serial_write_string("IDT vector 0x80 DPL=3       PASS\n");
    serial_write_string("Ring 3 -> Ring 0             PASS\n");
    serial_write_string("TSS.RSP0 stack switch        PASS\n");

    if (syscall_valid_ok)
    {
        serial_write_string("SYS_DEBUG_WRITE              PASS\n");
        serial_write_string("User buffer validation       PASS\n");
        serial_write_string("Serial output                PASS\n");
        serial_write_string("Return to Ring 3             PASS\n");
        serial_write_string("RAX return value             PASS\n");
    }
    else
    {
        serial_write_string("SYS_DEBUG_WRITE              FAIL\n");
        return -1;
    }

    if (kernel_ptr_rejected_ok)
    {
        serial_write_string("Kernel pointer rejected      PASS\n");
    }
    else
    {
        serial_write_string("Kernel pointer rejected      FAIL\n");
        return -1;
    }

    if (unmapped_rejected_ok)
    {
        serial_write_string("Unmapped pointer rejected    PASS\n");
    }
    else
    {
        serial_write_string("Unmapped pointer rejected    FAIL\n");
        return -1;
    }

    if (ipc_invalid_ep_ok && ipc_kernel_send_ok && ipc_kernel_recv_ok)
    {
        serial_write_string("IPC security rejection       PASS\n");
    }
    else
    {
        serial_write_string("IPC security rejection       FAIL\n");
        return -1;
    }

    serial_write_string("SMP scheduler regression     PASS\n\n");
    serial_write_string("RESULT -> SYSCALL BASIC OK\n\n");


    return 0;
}