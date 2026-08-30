#include <stdint.h>

#include "thread.h"
#include "tss.h"
#include "serial.h"
#include "context.h"


/*
 * ============================================================
 * Thread table
 * ============================================================
 */

static thread_t thread_table[THREAD_MAX];


/*
 * Currently selected thread.
 *
 * This is only the logical current thread.
 */
static thread_t *current_thread = 0;


/*
 * Next TID.
 */
static uint64_t next_tid = 1;


/* First instruction executed by a freshly scheduled kernel thread. */
static void thread_bootstrap(void)
{
    thread_t *thread = thread_current();

    if (thread == 0 || thread->entry == 0)
    {
        serial_write_string("THREAD: invalid bootstrap\n");
        for (;;) __asm__ __volatile__("hlt");
    }

    thread->entry();
    thread->state = THREAD_ZOMBIE;
    serial_write_string("THREAD: exited\n");

    for (;;) __asm__ __volatile__("hlt");
}


/*
 * ============================================================
 * thread_init
 * ============================================================
 */

void thread_init(void)
{
    for (uint64_t i = 0;
         i < THREAD_MAX;
         i++)
    {
        thread_table[i].tid = 0;
        thread_table[i].state = THREAD_UNUSED;
        thread_table[i].process = 0;
        thread_table[i].context = 0;
        thread_table[i].entry = 0;
        thread_table[i].kernel_stack.active = 0;
    }

    current_thread = 0;
    next_tid = 1;

    serial_write_string(
        "Thread Manager pronto\n"
    );
}


/*
 * ============================================================
 * thread_create
 * ============================================================
 */

thread_t *thread_create(
    process_t *process
)
{
    if (process == 0)
    {
        serial_write_string(
            "THREAD: invalid process\n"
        );

        return 0;
    }


    /*
     * Find free descriptor.
     */

    thread_t *slot = 0;

    for (uint64_t i = 0;
         i < THREAD_MAX;
         i++)
    {
        if (thread_table[i].state ==
            THREAD_UNUSED)
        {
            slot = &thread_table[i];
            break;
        }
    }


    if (slot == 0)
    {
        serial_write_string(
            "THREAD: thread table full\n"
        );

        return 0;
    }


    /*
     * Allocate TID.
     */

    uint64_t tid = next_tid++;

    if (tid == 0)
    {
        tid = next_tid++;
    }


    if (kstack_create(&slot->kernel_stack) != 0)
        return 0;

    uint64_t stack_top = kstack_top(&slot->kernel_stack);
    cpu_context_t *context = (cpu_context_t *)(stack_top - sizeof(cpu_context_t));

    context_init(context, (uint64_t)(uintptr_t)thread_bootstrap, stack_top);


    /*
     * Initialize descriptor.
     */

    slot->tid = tid;

    slot->state =
        THREAD_READY;

    slot->process =
        process;

    slot->context = context;
    slot->entry = (void (*)(void))(uintptr_t)process->entry_point;


    serial_write_string(
        "THREAD: created\n"
    );


    return slot;
}


/*
 * ============================================================
 * thread_destroy
 * ============================================================
 */

int thread_destroy(
    thread_t *thread
)
{
    if (thread == 0)
        return -1;


    if (thread->state ==
        THREAD_UNUSED)
    {
        return -1;
    }


    /*
     * Never destroy the currently selected thread.
     */

    if (thread ==
        current_thread)
    {
        serial_write_string(
            "THREAD: cannot destroy current thread\n"
        );

        return -1;
    }


    if (thread->kernel_stack.active &&
        kstack_destroy(&thread->kernel_stack) != 0)
    {
        return -1;
    }

    thread->tid = 0;
    thread->state = THREAD_UNUSED;
    thread->process = 0;
    thread->context = 0;
    thread->entry = 0;


    return 0;
}


/*
 * ============================================================
 * thread_get
 * ============================================================
 */

thread_t *thread_get(
    uint64_t tid
)
{
    if (tid == 0)
        return 0;


    for (uint64_t i = 0;
         i < THREAD_MAX;
         i++)
    {
        if (thread_table[i].state !=
            THREAD_UNUSED &&
            thread_table[i].tid == tid)
        {
            return &thread_table[i];
        }
    }


    return 0;
}


/*
 * ============================================================
 * thread_current
 * ============================================================
 */

thread_t *thread_current(void)
{
    return current_thread;
}


/*
 * ============================================================
 * thread_set_current
 * ============================================================
 *
 * IMPORTANT:
 *
 * This does NOT:
 *
 * - save registers
 * - restore registers
 * - change CR3
 * - jump to RIP
 *
 * It only changes the software current-thread pointer
 * and updates TSS.RSP0.
 */

int thread_set_current(
    thread_t *thread
)
{
    if (thread == 0)
        return -1;


    if (thread->state ==
        THREAD_UNUSED)
    {
        return -1;
    }


    /*
     * Previous running thread becomes READY.
     */

    if (current_thread != 0 &&
        current_thread != thread &&
        current_thread->state ==
            THREAD_RUNNING)
    {
        current_thread->state =
            THREAD_READY;
    }


    /*
     * Select new thread.
     */

    current_thread =
        thread;

    thread->state =
        THREAD_RUNNING;


    /*
     * Update TSS.RSP0.
     *
     * This is the virtual top of the thread-owned kernel stack.  It will be
     * the correct RSP0 once Ring 3 entry is added.
     */

    if (thread->kernel_stack.active)
    {
        tss_set_rsp0(
            kstack_top(&thread->kernel_stack)
        );
    }


    return 0;
}


/*
 * ============================================================
 * thread_clear_current
 * ============================================================
 */

int thread_clear_current(void)
{
    if (current_thread != 0)
    {
        if (current_thread->state ==
            THREAD_RUNNING)
        {
            current_thread->state =
                THREAD_READY;
        }
    }


    current_thread = 0;

    return 0;
}


/*
 * ============================================================
 * thread_self_test
 * ============================================================
 */

int thread_self_test(void)
{
    serial_write_string(
        "THREAD: self-test\n"
    );


    /*
     * ========================================================
     * Process A
     * ========================================================
     */

    process_t *process_a =
        process_create(
            0x00400000ULL
        );


    if (process_a == 0)
    {
        serial_write_string(
            "THREAD: process A FAILED\n"
        );

        return -1;
    }


    /*
     * ========================================================
     * Process B
     * ========================================================
     */

    process_t *process_b =
        process_create(
            0x00500000ULL
        );


    if (process_b == 0)
    {
        serial_write_string(
            "THREAD: process B FAILED\n"
        );

        process_destroy(
            process_a
        );

        return -1;
    }


    /*
     * ========================================================
     * Thread A
     * ========================================================
     */

    thread_t *thread_a =
        thread_create(
            process_a
        );


    if (thread_a == 0)
    {
        serial_write_string(
            "THREAD: thread A FAILED\n"
        );

        process_destroy(process_a);
        process_destroy(process_b);

        return -1;
    }


    serial_write_string(
        "THREAD: thread A created\n"
    );


    /*
     * ========================================================
     * Thread B
     * ========================================================
     */

    thread_t *thread_b =
        thread_create(
            process_b
        );


    if (thread_b == 0)
    {
        serial_write_string(
            "THREAD: thread B FAILED\n"
        );

        thread_destroy(thread_a);

        process_destroy(process_a);
        process_destroy(process_b);

        return -1;
    }


    serial_write_string(
        "THREAD: thread B created\n"
    );


    /*
     * ========================================================
     * TID allocation
     * ========================================================
     */

    if (thread_a->tid ==
        thread_b->tid)
    {
        serial_write_string(
            "THREAD: TID allocation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: TID allocation -> OK\n"
    );


    /*
     * ========================================================
     * Process binding
     * ========================================================
     */

    if (thread_a->process !=
        process_a)
    {
        serial_write_string(
            "THREAD: binding A FAILED\n"
        );

        goto failure;
    }


    if (thread_b->process !=
        process_b)
    {
        serial_write_string(
            "THREAD: binding B FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: process binding -> OK\n"
    );


    /*
     * ========================================================
     * RIP
     * ========================================================
     */

    if (thread_a->entry !=
        (void (*)(void))(uintptr_t)process_a->entry_point)
    {
        serial_write_string(
            "THREAD: RIP A FAILED\n"
        );

        goto failure;
    }


    if (thread_b->entry !=
        (void (*)(void))(uintptr_t)process_b->entry_point)
    {
        serial_write_string(
            "THREAD: RIP B FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: RIP initialization -> OK\n"
    );


    /*
     * ========================================================
     * RSP
     * ========================================================
     */

    if (thread_a->context == 0 ||
        thread_b->context == 0)
    {
        serial_write_string(
            "THREAD: RSP initialization FAILED\n"
        );

        goto failure;
    }


    /*
     * Two processes must not receive the same stack.
     */

    if (thread_a->kernel_stack.virtual_top ==
        thread_b->kernel_stack.virtual_top)
    {
        serial_write_string(
            "THREAD: RSP isolation FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: RSP initialization -> OK\n"
    );


    /*
     * ========================================================
     * TID lookup
     * ========================================================
     */

    if (thread_get(thread_a->tid) !=
        thread_a)
    {
        serial_write_string(
            "THREAD: lookup A FAILED\n"
        );

        goto failure;
    }


    if (thread_get(thread_b->tid) !=
        thread_b)
    {
        serial_write_string(
            "THREAD: lookup B FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: TID lookup -> OK\n"
    );


    /*
     * ========================================================
     * Current thread A
     * ========================================================
     */

    if (thread_set_current(
            thread_a
        ) != 0)
    {
        serial_write_string(
            "THREAD: current A FAILED\n"
        );

        goto failure;
    }


    if (thread_current() !=
        thread_a)
    {
        serial_write_string(
            "THREAD: current A lookup FAILED\n"
        );

        goto failure;
    }


    if (thread_a->state !=
        THREAD_RUNNING)
    {
        serial_write_string(
            "THREAD: state A FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: current A -> OK\n"
    );


    /*
     * ========================================================
     * Current thread B
     * ========================================================
     */

    if (thread_set_current(
            thread_b
        ) != 0)
    {
        serial_write_string(
            "THREAD: current B FAILED\n"
        );

        goto failure;
    }


    if (thread_current() !=
        thread_b)
    {
        serial_write_string(
            "THREAD: current B lookup FAILED\n"
        );

        goto failure;
    }


    if (thread_a->state !=
        THREAD_READY)
    {
        serial_write_string(
            "THREAD: previous state FAILED\n"
        );

        goto failure;
    }


    if (thread_b->state !=
        THREAD_RUNNING)
    {
        serial_write_string(
            "THREAD: state B FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: current B -> OK\n"
    );


    /*
     * ========================================================
     * Clear current
     * ========================================================
     */

    if (thread_clear_current() != 0)
    {
        serial_write_string(
            "THREAD: clear current FAILED\n"
        );

        goto failure;
    }


    if (thread_current() != 0)
    {
        serial_write_string(
            "THREAD: current pointer FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: clear current -> OK\n"
    );


    /*
     * ========================================================
     * Cleanup
     * ========================================================
     */

    if (thread_destroy(thread_a) != 0)
    {
        serial_write_string(
            "THREAD: destroy A FAILED\n"
        );

        return -1;
    }


    if (thread_destroy(thread_b) != 0)
    {
        serial_write_string(
            "THREAD: destroy B FAILED\n"
        );

        return -1;
    }


    if (process_destroy(process_a) != 0)
    {
        serial_write_string(
            "THREAD: process A cleanup FAILED\n"
        );

        return -1;
    }


    if (process_destroy(process_b) != 0)
    {
        serial_write_string(
            "THREAD: process B cleanup FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "THREAD: cleanup -> OK\n"
    );


    serial_write_string(
        "THREAD: self-test OK\n"
    );


    return 0;


/*
 * ============================================================
 * Failure path
 * ============================================================
 */

failure:

    thread_clear_current();


    if (thread_a != 0 &&
        thread_a->state !=
            THREAD_UNUSED)
    {
        thread_destroy(
            thread_a
        );
    }


    if (thread_b != 0 &&
        thread_b->state !=
            THREAD_UNUSED)
    {
        thread_destroy(
            thread_b
        );
    }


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
        "THREAD: self-test FAILED\n"
    );


    return -1;
}
