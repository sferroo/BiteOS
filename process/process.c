#include <stdint.h>

#include "process.h"
#include "pmm.h"
#include "serial.h"


/*
 * ============================================================
 * Process table
 * ============================================================
 */

static process_t process_table[PROCESS_MAX];


/*
 * Currently selected process.
 *
 * IMPORTANT:
 *
 * This is only the logical current process.
 *
 * We are NOT switching CR3 or CPU registers yet.
 */
static process_t *current_process = 0;


/*
 * Next PID.
 */
static uint64_t next_pid = 1;


/*
 * ============================================================
 * process_init
 * ============================================================
 */

void process_init(void)
{
    for (uint64_t i = 0;
         i < PROCESS_MAX;
         i++)
    {
        process_table[i].pid = 0;

        process_table[i].state =
            PROCESS_UNUSED;

        process_table[i].address_space =
            0;

        process_table[i].kernel_stack_physical =
            0;

        process_table[i].entry_point =
            0;

        process_table[i].exit_code =
            0;

        process_table[i].thread_count =
            0;

        process_table[i].exit_code_set =
            0;
    }


    current_process = 0;

    next_pid = 1;


    serial_write_string(
        "Process Manager pronto\n"
    );
}


/*
 * ============================================================
 * process_create
 * ============================================================
 *
 * Creates:
 *
 *     Process
 *       |
 *       +-- PID
 *       |
 *       +-- Address Space
 *       |
 *       +-- Kernel Stack
 *       |
 *       +-- Entry Point
 *
 * The new process starts in READY state.
 */

process_t *process_create(
    uint64_t entry_point
)
{
    /*
     * --------------------------------------------------------
     * Find free process slot.
     * --------------------------------------------------------
     */

    process_t *slot = 0;


    for (uint64_t i = 0;
         i < PROCESS_MAX;
         i++)
    {
        if (process_table[i].state ==
            PROCESS_UNUSED)
        {
            slot = &process_table[i];

            break;
        }
    }


    if (slot == 0)
    {
        serial_write_string(
            "PROCESS: process table full\n"
        );

        return 0;
    }


    /*
     * --------------------------------------------------------
     * Create private address space.
     * --------------------------------------------------------
     */

    address_space_t *space =
        address_space_create();


    if (space == 0)
    {
        serial_write_string(
            "PROCESS: address space creation FAILED\n"
        );

        return 0;
    }


    /*
     * --------------------------------------------------------
     * Allocate kernel stack page.
     * --------------------------------------------------------
     *
     * Current implementation uses one physical page.
     *
     * Later:
     *
     *     multiple pages
     *     virtual mapping
     *     guard page
     *     stack pointer
     *
     * will be implemented.
     */

    uint64_t kernel_stack =
        pmm_alloc_page();


    if (kernel_stack == 0)
    {
        serial_write_string(
            "PROCESS: kernel stack allocation FAILED\n"
        );

        address_space_destroy(
            space
        );

        return 0;
    }


    /*
     * --------------------------------------------------------
     * Allocate PID.
     * --------------------------------------------------------
     */

    uint64_t pid =
        next_pid++;


    /*
     * Avoid PID zero.
     */

    if (pid == 0)
    {
        pid =
            next_pid++;
    }


    /*
     * --------------------------------------------------------
     * Initialize process descriptor.
     * --------------------------------------------------------
     */

    slot->pid =
        pid;

    slot->state =
        PROCESS_READY;

    slot->address_space =
        space;

    slot->kernel_stack_physical =
        kernel_stack;

    slot->entry_point =
        entry_point;

    slot->exit_code =
        0;

    slot->thread_count =
        0;

    slot->exit_code_set =
        0;


    serial_write_string(
        "PROCESS: created\n"
    );


    return slot;
}


/*
 * ============================================================
 * process_destroy
 * ============================================================
 */

int process_destroy(
    process_t *process
)
{
    if (process == 0)
        return -1;


    if (process->state ==
        PROCESS_UNUSED)
    {
        return -1;
    }


    /*
     * We cannot destroy the logical current process.
     */

    if (process ==
        current_process)
    {
        serial_write_string(
            "PROCESS: cannot destroy current process\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Destroy address space.
     * --------------------------------------------------------
     */

    if (process->address_space != 0)
    {
        if (address_space_destroy(
                process->address_space) != 0)
        {
            serial_write_string(
                "PROCESS: address space destroy FAILED\n"
            );

            return -1;
        }
    }


    /*
     * --------------------------------------------------------
     * Free kernel stack page.
     * --------------------------------------------------------
     */

    if (process->kernel_stack_physical != 0)
    {
        if (pmm_free_page(
                process->kernel_stack_physical) != 0)
        {
            serial_write_string(
                "PROCESS: kernel stack free FAILED\n"
            );

            return -1;
        }
    }


    /*
     * --------------------------------------------------------
     * Clear process descriptor.
     * --------------------------------------------------------
     */

    process->pid = 0;

    process->state =
        PROCESS_UNUSED;

    process->address_space =
        0;

    process->kernel_stack_physical =
        0;

    process->entry_point =
        0;

    process->exit_code =
        0;

    process->thread_count =
        0;

    process->exit_code_set =
        0;


    return 0;
}


/*
 * ============================================================
 * process_get
 * ============================================================
 */

process_t *process_get(
    uint64_t pid
)
{
    if (pid == 0)
        return 0;


    for (uint64_t i = 0;
         i < PROCESS_MAX;
         i++)
    {
        if (process_table[i].state !=
            PROCESS_UNUSED &&
            process_table[i].pid == pid)
        {
            return &process_table[i];
        }
    }


    return 0;
}


/*
 * ============================================================
 * process_current
 * ============================================================
 */

process_t *process_current(void)
{
    return current_process;
}


/*
 * ============================================================
 * process_set_current
 * ============================================================
 *
 * IMPORTANT:
 *
 * This is NOT a real context switch.
 *
 * It only changes which process the Process Manager
 * considers logically current.
 */

int process_set_current(
    process_t *process
)
{
    if (process == 0)
        return -1;


    if (process->state ==
        PROCESS_UNUSED)
    {
        return -1;
    }


    /*
     * Return previous process to READY.
     */

    if (current_process != 0 &&
        current_process != process &&
        current_process->state ==
            PROCESS_RUNNING)
    {
        current_process->state =
            PROCESS_READY;
    }


    current_process =
        process;


    process->state =
        PROCESS_RUNNING;


    return 0;
}


/*
 * ============================================================
 * process_clear_current
 * ============================================================
 */

int process_clear_current(void)
{
    if (current_process != 0)
    {
        if (current_process->state ==
            PROCESS_RUNNING)
        {
            current_process->state =
                PROCESS_READY;
        }
    }


    current_process = 0;


    return 0;
}


/*
 * ============================================================
 * process_dump
 * ============================================================
 */

void process_dump(
    process_t *process
)
{
    if (process == 0)
    {
        serial_write_string(
            "PROCESS: NULL\n"
        );

        return;
    }


    serial_write_string(
        "PROCESS: valid\n"
    );
}


/*
 * ============================================================
 * process_self_test
 * ============================================================
 *
 * Tests:
 *
 *     PID allocation
 *     Address Space isolation
 *     Kernel stack isolation
 *     Process lookup
 *     Process state transitions
 *     Current process handling
 *     Cleanup
 *
 * This test does NOT perform:
 *
 *     CR3 switch
 *     CPU context switch
 *     Ring 3
 *     Scheduler
 */

int process_self_test(void)
{
    serial_write_string(
        "PROCESS: self-test\n"
    );


    /*
     * ========================================================
     * Create process A
     * ========================================================
     */

    process_t *process_a =
        process_create(
            0x00400000ULL
        );


    if (process_a == 0)
    {
        serial_write_string(
            "PROCESS: create A FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "PROCESS: process A created\n"
    );


    /*
     * ========================================================
     * Create process B
     * ========================================================
     */

    process_t *process_b =
        process_create(
            0x00500000ULL
        );


    if (process_b == 0)
    {
        serial_write_string(
            "PROCESS: create B FAILED\n"
        );

        process_destroy(
            process_a
        );

        return -1;
    }


    serial_write_string(
        "PROCESS: process B created\n"
    );


    /*
     * ========================================================
     * Descriptor isolation
     * ========================================================
     */

    if (process_a ==
        process_b)
    {
        serial_write_string(
            "PROCESS: descriptor isolation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: descriptor isolation -> OK\n"
    );


    /*
     * ========================================================
     * Address space existence
     * ========================================================
     */

    if (process_a->address_space == 0 ||
        process_b->address_space == 0)
    {
        serial_write_string(
            "PROCESS: address space missing\n"
        );

        goto failure;
    }


    /*
     * ========================================================
     * PML4 isolation
     * ========================================================
     */

    if (process_a->address_space->
            pml4_physical ==
        process_b->address_space->
            pml4_physical)
    {
        serial_write_string(
            "PROCESS: PML4 isolation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: PML4 isolation -> OK\n"
    );


    /*
     * ========================================================
     * Kernel stack isolation
     * ========================================================
     */

    if (process_a->
            kernel_stack_physical ==
        process_b->
            kernel_stack_physical)
    {
        serial_write_string(
            "PROCESS: kernel stack isolation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: kernel stack isolation -> OK\n"
    );


    /*
     * ========================================================
     * PID allocation
     * ========================================================
     */

    if (process_a->pid ==
        process_b->pid)
    {
        serial_write_string(
            "PROCESS: PID allocation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: PID allocation -> OK\n"
    );


    /*
     * ========================================================
     * PID lookup
     * ========================================================
     */

    if (process_get(
            process_a->pid) !=
        process_a)
    {
        serial_write_string(
            "PROCESS: lookup A FAILED\n"
        );

        goto failure;
    }


    if (process_get(
            process_b->pid) !=
        process_b)
    {
        serial_write_string(
            "PROCESS: lookup B FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: PID lookup -> OK\n"
    );


    /*
     * ========================================================
     * Select process A
     * ========================================================
     */

    if (process_set_current(
            process_a) != 0)
    {
        serial_write_string(
            "PROCESS: set current A FAILED\n"
        );

        goto failure;
    }


    if (process_current() !=
        process_a)
    {
        serial_write_string(
            "PROCESS: current A FAILED\n"
        );

        goto failure;
    }


    if (process_a->state !=
        PROCESS_RUNNING)
    {
        serial_write_string(
            "PROCESS: state A FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: current A -> OK\n"
    );


    /*
     * ========================================================
     * Select process B
     * ========================================================
     *
     * Again:
     *
     * this is NOT a CPU context switch.
     */

    if (process_set_current(
            process_b) != 0)
    {
        serial_write_string(
            "PROCESS: set current B FAILED\n"
        );

        goto failure;
    }


    if (process_current() !=
        process_b)
    {
        serial_write_string(
            "PROCESS: current B FAILED\n"
        );

        goto failure;
    }


    if (process_a->state !=
        PROCESS_READY)
    {
        serial_write_string(
            "PROCESS: previous state FAILED\n"
        );

        goto failure;
    }


    if (process_b->state !=
        PROCESS_RUNNING)
    {
        serial_write_string(
            "PROCESS: state B FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: current B -> OK\n"
    );


    /*
     * ========================================================
     * Clear current process
     * ========================================================
     */

    process_clear_current();


    if (process_current() != 0)
    {
        serial_write_string(
            "PROCESS: clear current FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "PROCESS: clear current -> OK\n"
    );


    /*
     * ========================================================
     * Destroy A
     * ========================================================
     */

    if (process_destroy(
            process_a) != 0)
    {
        serial_write_string(
            "PROCESS: destroy A FAILED\n"
        );

        return -1;
    }


    /*
     * ========================================================
     * Destroy B
     * ========================================================
     */

    if (process_destroy(
            process_b) != 0)
    {
        serial_write_string(
            "PROCESS: destroy B FAILED\n"
        );

        return -1;
    }


    /*
     * ========================================================
     * Verify slots are free
     * ========================================================
     */

    if (process_get(1) != 0 ||
        process_get(2) != 0)
    {
        serial_write_string(
            "PROCESS: cleanup lookup FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "PROCESS: cleanup -> OK\n"
    );


    serial_write_string(
        "PROCESS: self-test OK\n"
    );


    return 0;


/*
 * ============================================================
 * Failure cleanup
 * ============================================================
 */

failure:

    /*
     * Clear logical current process first.
     */

    process_clear_current();


    /*
     * Both processes are now safe to destroy.
     */

    if (process_a != 0 &&
        process_a->state !=
            PROCESS_UNUSED)
    {
        process_destroy(
            process_a
        );
    }


    if (process_b != 0 &&
        process_b->state !=
            PROCESS_UNUSED)
    {
        process_destroy(
            process_b
        );
    }


    serial_write_string(
        "PROCESS: self-test FAILED\n"
    );


    return -1;
}