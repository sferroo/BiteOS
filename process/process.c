#include <stdint.h>

#include "process.h"
#include "pmm.h"
#include "serial.h"
#include "spinlock.h"


/*
 * ============================================================
 * Process table
 * ============================================================
 */

static process_t process_table[PROCESS_MAX];

/*
 * Protects process_table slot claim/release, next_pid, and
 * thread_count / state transitions that publish across CPUs.
 *
 * Ordering vs memory locks: take process_table_lock only while
 * NOT holding heap/as_table/vmm/pmm locks. Claim the slot, drop
 * this lock, then allocate address-space / pages.
 */
static spinlock_t process_table_lock = SPINLOCK_INITIALIZER;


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
     * Claim a free process slot under process_table_lock
     * before any PMM / address-space work (TOCTOU fix).
     * --------------------------------------------------------
     */

    process_t *slot = 0;
    uint64_t table_flags =
        spin_lock_irqsave(&process_table_lock);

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
        spin_unlock_irqrestore(&process_table_lock, table_flags);

        serial_write_string(
            "PROCESS: process table full\n"
        );

        return 0;
    }

    /*
     * Exclusive claim: non-UNUSED + pid 0 until publish.
     * process_get ignores pid 0; create will not re-pick.
     */
    slot->pid = 0;
    slot->state = PROCESS_READY;
    slot->address_space = 0;
    slot->kernel_stack_physical = 0;
    slot->entry_point = 0;
    slot->exit_code = 0;
    slot->thread_count = 0;
    slot->exit_code_set = 0;

    spin_unlock_irqrestore(&process_table_lock, table_flags);


    /*
     * --------------------------------------------------------
     * Create private address space.
     * --------------------------------------------------------
     */

    address_space_t *space =
        address_space_create();


    if (space == 0)
    {
        table_flags =
            spin_lock_irqsave(&process_table_lock);
        slot->state = PROCESS_UNUSED;
        slot->pid = 0;
        spin_unlock_irqrestore(&process_table_lock, table_flags);

        serial_write_string(
            "PROCESS: address space creation FAILED\n"
        );

        return 0;
    }


    /*
     * --------------------------------------------------------
     * Allocate kernel stack page.
     * --------------------------------------------------------
     */

    uint64_t kernel_stack =
        pmm_alloc_page();


    if (kernel_stack == 0)
    {
        address_space_destroy(
            space
        );

        table_flags =
            spin_lock_irqsave(&process_table_lock);
        slot->state = PROCESS_UNUSED;
        slot->pid = 0;
        spin_unlock_irqrestore(&process_table_lock, table_flags);

        serial_write_string(
            "PROCESS: kernel stack allocation FAILED\n"
        );

        return 0;
    }


    /*
     * --------------------------------------------------------
     * Publish PID and resources under the table lock.
     * --------------------------------------------------------
     */

    table_flags =
        spin_lock_irqsave(&process_table_lock);

    uint64_t pid =
        next_pid++;

    if (pid == 0)
    {
        pid =
            next_pid++;
    }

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

    spin_unlock_irqrestore(&process_table_lock, table_flags);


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

    address_space_t *space = 0;
    uint64_t kernel_stack = 0;

    uint64_t table_flags =
        spin_lock_irqsave(&process_table_lock);

    if (process->state ==
        PROCESS_UNUSED)
    {
        spin_unlock_irqrestore(&process_table_lock, table_flags);
        return -1;
    }

    /*
     * Destroy claim: pid == 0 means another CPU already owns
     * teardown (or create never published).
     */
    if (process->pid == 0)
    {
        spin_unlock_irqrestore(&process_table_lock, table_flags);
        return -1;
    }

    if (process ==
        current_process)
    {
        spin_unlock_irqrestore(&process_table_lock, table_flags);

        serial_write_string(
            "PROCESS: cannot destroy current process\n"
        );

        return -1;
    }

    space = process->address_space;
    kernel_stack = process->kernel_stack_physical;

    process->address_space = 0;
    process->kernel_stack_physical = 0;
    process->pid = 0;
    /* Keep state non-UNUSED until resources are freed. */

    spin_unlock_irqrestore(&process_table_lock, table_flags);


    if (space != 0)
    {
        if (address_space_destroy(
                space) != 0)
        {
            serial_write_string(
                "PROCESS: address space destroy FAILED\n"
            );

            table_flags =
                spin_lock_irqsave(&process_table_lock);
            process->address_space = space;
            process->kernel_stack_physical = kernel_stack;
            /* Leave pid 0 — quarantine incomplete destroy. */
            process->state = PROCESS_ZOMBIE;
            spin_unlock_irqrestore(&process_table_lock, table_flags);

            return -1;
        }
    }


    if (kernel_stack != 0)
    {
        if (pmm_free_page(
                kernel_stack) != 0)
        {
            serial_write_string(
                "PROCESS: kernel stack free FAILED\n"
            );

            table_flags =
                spin_lock_irqsave(&process_table_lock);
            process->kernel_stack_physical = kernel_stack;
            process->state = PROCESS_ZOMBIE;
            spin_unlock_irqrestore(&process_table_lock, table_flags);

            return -1;
        }
    }


    table_flags =
        spin_lock_irqsave(&process_table_lock);

    process->pid = 0;
    process->state = PROCESS_UNUSED;
    process->address_space = 0;
    process->kernel_stack_physical = 0;
    process->entry_point = 0;
    process->exit_code = 0;
    process->thread_count = 0;
    process->exit_code_set = 0;

    spin_unlock_irqrestore(&process_table_lock, table_flags);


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

    process_t *found = 0;

    uint64_t table_flags =
        spin_lock_irqsave(&process_table_lock);

    for (uint64_t i = 0;
         i < PROCESS_MAX;
         i++)
    {
        if (process_table[i].state !=
            PROCESS_UNUSED &&
            process_table[i].pid == pid)
        {
            found = &process_table[i];
            break;
        }
    }

    spin_unlock_irqrestore(&process_table_lock, table_flags);

    return found;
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

    uint64_t table_flags =
        spin_lock_irqsave(&process_table_lock);

    if (process->state ==
        PROCESS_UNUSED ||
        process->pid == 0)
    {
        spin_unlock_irqrestore(&process_table_lock, table_flags);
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

    spin_unlock_irqrestore(&process_table_lock, table_flags);

    return 0;
}


int process_clear_current(void)
{
    uint64_t table_flags =
        spin_lock_irqsave(&process_table_lock);

    current_process = 0;

    spin_unlock_irqrestore(&process_table_lock, table_flags);

    return 0;
}



/*
 * ============================================================
 * process_dump
 * ============================================================
 */

void process_note_thread_born(
    process_t *process
)
{
    if (process == 0)
        return;

    uint64_t table_flags =
        spin_lock_irqsave(&process_table_lock);

    if (process->state != PROCESS_UNUSED &&
        process->pid != 0)
    {
        process->thread_count++;
    }

    spin_unlock_irqrestore(&process_table_lock, table_flags);
}


uint32_t process_note_thread_gone(
    process_t *process
)
{
    uint32_t remaining = 0;

    if (process == 0)
        return 0;

    uint64_t table_flags =
        spin_lock_irqsave(&process_table_lock);

    if (process->state != PROCESS_UNUSED)
    {
        if (process->thread_count > 0)
            process->thread_count--;

        remaining = process->thread_count;

        if (remaining == 0)
            process->state = PROCESS_ZOMBIE;
    }

    spin_unlock_irqrestore(&process_table_lock, table_flags);

    return remaining;
}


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