#include <stdint.h>

#include "thread.h"
#include "tss.h"
#include "serial.h"
#include "context.h"
#include "vmm.h"
#include "cpu.h"
#include "spinlock.h"


/*
 * ============================================================
 * Thread table
 * ============================================================
 */

static thread_t thread_table[
    THREAD_MAX
];

/*
 * Protects thread_table slot claim/release and next_tid.
 * Claim under this lock, drop it before kstack_create (VMM/PMM).
 */
static spinlock_t thread_table_lock = SPINLOCK_INITIALIZER;


/*
 * ============================================================
 * Current thread
 * ============================================================
 */




/*
 * ============================================================
 * Next TID
 * ============================================================
 */

static uint64_t next_tid = 1;


/*
 * ============================================================
 * Default CPU affinity
 * ============================================================
 *
 * Normal workload threads are allowed to execute on every CPU
 * already known to the CPU manager.  We deliberately use the
 * registered topology rather than the online count: APs may still
 * be offline when a thread is created, but they are valid future
 * execution targets once they come online.
 *
 * Idle threads remain explicitly pinned by cpu_create_idle_thread().
 * ============================================================
 */
static uint64_t thread_default_affinity_mask(void)
{
    uint64_t mask = 0;
    uint64_t count = cpu_count();

    if (count > 64)
        count = 64;

    for (uint64_t i = 0; i < count; ++i)
    {
        cpu_t *cpu = cpu_get(i);

        if (cpu == 0 || !cpu->present)
            continue;

        mask |= (1ULL << i);
    }

    /* CPU0 is the safe fallback if topology is not initialized. */
    if (mask == 0)
        mask = 0x1ULL;

    return mask;
}


/*
 * ============================================================
 * Thread bootstrap
 * ============================================================
 *
 * First instruction executed by a freshly
 * scheduled kernel thread.
 *
 * ============================================================
 */
static void thread_bootstrap(void)
{
    serial_write_string(
        "[THREAD] BOOTSTRAP ENTER\n"
    );

    thread_t *thread =
        thread_current();

    serial_write_string(
        "[THREAD] CURRENT RESOLVED\n"
    );

    if (
        thread == 0 ||
        thread->entry == 0
    )
    {
        serial_write_string(
            "THREAD: invalid bootstrap\n"
        );

        for (;;)
        {
            __asm__ __volatile__(
                "hlt"
            );
        }
    }

    serial_write_string(
        "[THREAD] ENTRY CALL\n"
    );

    thread->entry();

    thread->state =
        THREAD_ZOMBIE;

    serial_write_string(
        "THREAD: exited\n"
    );

    for (;;)
    {
        __asm__ __volatile__(
            "hlt"
        );
    }
}


/*
 * ============================================================
 * thread_init
 * ============================================================
 */

void thread_init(void)
{
    for (
        uint64_t i = 0;
        i < THREAD_MAX;
        i++
    )
    {
        thread_table[i].tid =
            0;


        thread_table[i].state =
            THREAD_UNUSED;


        thread_table[i].process =
            0;


        thread_table[i].context =
            0;


        thread_table[i].entry =
            0;


        thread_table[i].kernel_stack.active =
            0;


        /*
         * Scheduler fields.
         */

        thread_table[i].priority =
            0;


        thread_table[i].runqueue_next =
            0;


        thread_table[i].runqueue_prev =
            0;


        thread_table[i].runqueue_linked =
            0;

        thread_table[i].affinity_mask =
            0x1ULL;

        thread_table[i].is_idle =
            0;

        thread_table[i].exit_code =
            0;
    }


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
     * ========================================================
     * Claim free descriptor under thread_table_lock
     * ========================================================
     */

    thread_t *slot = 0;

    uint64_t table_flags =
        spin_lock_irqsave(&thread_table_lock);

    for (
        uint64_t i = 0;
        i < THREAD_MAX;
        i++
    )
    {
        if (
            thread_table[i].state ==
            THREAD_UNUSED
        )
        {
            slot =
                &thread_table[i];

            break;
        }
    }


    if (slot == 0)
    {
        spin_unlock_irqrestore(&thread_table_lock, table_flags);

        serial_write_string(
            "THREAD: thread table full\n"
        );

        return 0;
    }


    uint64_t tid =
        next_tid++;


    if (tid == 0)
    {
        tid =
            next_tid++;
    }

    /*
     * Exclusive claim: non-UNUSED + tid published so destroy
     * can detect a live slot; create will not re-pick.
     */
    slot->tid = tid;
    slot->state = THREAD_READY;
    slot->process = 0;
    slot->context = 0;
    slot->entry = 0;
    slot->kernel_stack.active = 0;
    slot->priority = 0;
    slot->runqueue_next = 0;
    slot->runqueue_prev = 0;
    slot->runqueue_linked = 0;
    slot->affinity_mask = 0x1ULL;
    slot->is_idle = 0;
    slot->exit_code = 0;

    spin_unlock_irqrestore(&thread_table_lock, table_flags);


    /*
     * ========================================================
     * Create kernel stack
     * ========================================================
     */

    if (
        kstack_create(
            &slot->kernel_stack
        ) != 0
    )
    {
        table_flags =
            spin_lock_irqsave(&thread_table_lock);
        slot->tid = 0;
        slot->state = THREAD_UNUSED;
        spin_unlock_irqrestore(&thread_table_lock, table_flags);

        serial_write_string(
            "THREAD: kernel stack creation FAILED\n"
        );

        return 0;
    }


    /*
     * ========================================================
     * Build initial CPU context
     * ========================================================
     */

    uint64_t stack_top =
        kstack_top(
            &slot->kernel_stack
        );


    cpu_context_t *context =
        (cpu_context_t *)
        (
            stack_top -
            sizeof(cpu_context_t)
        );


    context_init(
        context,
        (uint64_t)
            (uintptr_t)
            thread_bootstrap,
        stack_top
    );


    /*
     * ========================================================
     * Publish descriptor fields
     * ========================================================
     */

    table_flags =
        spin_lock_irqsave(&thread_table_lock);

    slot->tid =
        tid;

    slot->state =
        THREAD_READY;

    slot->process =
        process;

    slot->context =
        context;

    slot->entry =
        (void (*)(void))
        (uintptr_t)
        process->entry_point;

    slot->priority =
        0;

    slot->runqueue_next =
        0;

    slot->runqueue_prev =
        0;

    slot->runqueue_linked =
        0;

    slot->affinity_mask =
        thread_default_affinity_mask();

    slot->is_idle =
        0;

    slot->exit_code =
        0;

    spin_unlock_irqrestore(&thread_table_lock, table_flags);

    process_note_thread_born(process);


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

    process_t *owner = 0;
    int stack_active = 0;

    uint64_t table_flags =
        spin_lock_irqsave(&thread_table_lock);

    if (
        thread->state ==
        THREAD_UNUSED
    )
    {
        spin_unlock_irqrestore(&thread_table_lock, table_flags);
        return -1;
    }

    /*
     * Destroy claim: tid == 0 means another CPU owns teardown.
     */
    if (thread->tid == 0)
    {
        spin_unlock_irqrestore(&thread_table_lock, table_flags);
        return -1;
    }


    /*
     * Never destroy current thread.
     */

    if (
        thread ==
        thread_current()
    )
    {
        spin_unlock_irqrestore(&thread_table_lock, table_flags);

        serial_write_string(
            "THREAD: cannot destroy current thread\n"
        );

        return -1;
    }


    /*
     * Thread must not remain inside a runqueue.
     */

    if (
        thread->runqueue_linked != 0
    )
    {
        spin_unlock_irqrestore(&thread_table_lock, table_flags);

        serial_write_string(
            "THREAD: cannot destroy queued thread\n"
        );

        return -1;
    }

    owner = thread->process;
    thread->process = 0;
    thread->tid = 0;
    stack_active = thread->kernel_stack.active;
    /* Keep state non-UNUSED until stack reclaim finishes. */

    spin_unlock_irqrestore(&thread_table_lock, table_flags);


    /*
     * Destroy kernel stack.
     */

    if (stack_active)
    {
        if (
            kstack_destroy(
                &thread->kernel_stack
            ) != 0
        )
        {
            serial_write_string(
                "THREAD: kernel stack destroy FAILED\n"
            );

            table_flags =
                spin_lock_irqsave(&thread_table_lock);
            thread->process = owner;
            thread->state = THREAD_ZOMBIE;
            spin_unlock_irqrestore(&thread_table_lock, table_flags);

            return -1;
        }
    }


    if (owner != 0)
        process_note_thread_gone(owner);


    table_flags =
        spin_lock_irqsave(&thread_table_lock);

    thread->tid =
        0;

    thread->state =
        THREAD_UNUSED;

    thread->process =
        0;

    thread->exit_code =
        0;

    thread->context =
        0;

    thread->entry =
        0;

    thread->priority =
        0;

    thread->runqueue_next =
        0;

    thread->runqueue_prev =
        0;

    thread->runqueue_linked =
        0;

    thread->affinity_mask =
        0;

    thread->is_idle =
        0;

    spin_unlock_irqrestore(&thread_table_lock, table_flags);


    return 0;
}



void thread_reaper_release(
    thread_t *thread
)
{
    if (thread == 0)
        return;

    uint64_t table_flags =
        spin_lock_irqsave(&thread_table_lock);

    if (thread->state == THREAD_UNUSED)
    {
        spin_unlock_irqrestore(&thread_table_lock, table_flags);
        return;
    }

    /*
     * Only the reaper should call this on THREAD_ZOMBIE after
     * kstack reclaim. Refuse to free a still-linked thread.
     */
    if (thread->runqueue_linked != 0)
    {
        spin_unlock_irqrestore(&thread_table_lock, table_flags);
        serial_write_string(
            "THREAD: reaper_release refused (still queued)\n"
        );
        return;
    }

    thread->tid = 0;
    thread->state = THREAD_UNUSED;
    thread->process = 0;
    thread->exit_code = 0;
    thread->context = 0;
    thread->entry = 0;
    thread->priority = 0;
    thread->runqueue_next = 0;
    thread->runqueue_prev = 0;
    thread->runqueue_linked = 0;
    thread->affinity_mask = 0;
    thread->is_idle = 0;
    /* kernel_stack.active must already be 0 (kstack_destroy). */

    spin_unlock_irqrestore(&thread_table_lock, table_flags);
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

    thread_t *found = 0;

    uint64_t table_flags =
        spin_lock_irqsave(&thread_table_lock);

    for (
        uint64_t i = 0;
        i < THREAD_MAX;
        i++
    )
    {
        if (
            thread_table[i].state !=
                THREAD_UNUSED &&
            thread_table[i].tid == tid
        )
        {
            found = &thread_table[i];
            break;
        }
    }

    spin_unlock_irqrestore(&thread_table_lock, table_flags);

    return found;
}





/*
 * ============================================================
 * thread_current
 * ============================================================
 */

thread_t *thread_current(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return 0;

    return cpu->current;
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
 * It changes the software current-thread pointer
 * and updates TSS.RSP0.
 * ============================================================
 */

int thread_set_current(
    thread_t *thread
)
{
    if (thread == 0)
        return -1;


    if (
        thread->state ==
        THREAD_UNUSED
    )
    {
        return -1;
    }


    /*
     * Previous running thread becomes READY.
     */

    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return -1;


    if (
        cpu->current != 0 &&
        cpu->current != thread &&
        cpu->current->state ==
            THREAD_RUNNING
    )
    {
        cpu->current->state =
            THREAD_READY;
    }


    /*
     * Select new thread.
     */

    cpu->current =
        thread;


    thread->state =
        THREAD_RUNNING;


    /*
     * ========================================================
     * TSS.RSP0
     * ========================================================
     */

    if (
        thread->kernel_stack.active
    )
    {
        tss_set_rsp0_cpu(
            cpu->id,
            kstack_top(
                &thread->kernel_stack
            )
        );
    }


    return 0;
}



/*
 * ============================================================
 * CPU affinity
 * ============================================================
 */

int thread_set_affinity(
    thread_t *thread,
    uint64_t affinity_mask
)
{
    if (thread == 0)
        return -1;

    if (thread->state == THREAD_UNUSED)
        return -1;

    /*
     * An empty affinity mask would make the thread
     * impossible to schedule.
     */
    if (affinity_mask == 0)
        return -1;

    thread->affinity_mask =
        affinity_mask;

    return 0;
}


uint64_t thread_get_affinity(
    const thread_t *thread
)
{
    if (thread == 0)
        return 0;

    return thread->affinity_mask;
}


int thread_can_run_on_cpu(
    const thread_t *thread,
    uint64_t cpu_id
)
{
    if (thread == 0)
        return 0;

    if (cpu_id >= 64)
        return 0;

    return (
        thread->affinity_mask &
        (1ULL << cpu_id)
    ) != 0;
}


/*
 * ============================================================
 * thread_clear_current
 * ============================================================
 */

int thread_clear_current(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return -1;


    if (cpu->current != 0)
    {
        if (
            cpu->current->state ==
            THREAD_RUNNING
        )
        {
            cpu->current->state =
                THREAD_READY;
        }
    }


    cpu->current =
        0;


    return 0;
}


/*
 * ============================================================
 * thread_self_test
 * ============================================================
 *
 * The existing self-test can remain here.
 *
 * IMPORTANT:
 *
 * The scheduler additions above do not alter the process
 * isolation tests.
 * ============================================================
 */

int thread_self_test(void)
{
    serial_write_string(
        "THREAD: self-test\n"
    );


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


    thread_t *thread_a =
        thread_create(
            process_a
        );


    if (thread_a == 0)
    {
        serial_write_string(
            "THREAD: thread A FAILED\n"
        );

        process_destroy(
            process_a
        );

        process_destroy(
            process_b
        );

        return -1;
    }


    thread_t *thread_b =
        thread_create(
            process_b
        );


    if (thread_b == 0)
    {
        serial_write_string(
            "THREAD: thread B FAILED\n"
        );

        thread_destroy(
            thread_a
        );

        process_destroy(
            process_a
        );

        process_destroy(
            process_b
        );

        return -1;
    }


    /*
     * TID.
     */

    if (
        thread_a->tid ==
        thread_b->tid
    )
    {
        serial_write_string(
            "THREAD: TID allocation FAILED\n"
        );

        goto failure;
    }


    /*
     * Process binding.
     */

    if (
        thread_a->process !=
        process_a
    )
    {
        serial_write_string(
            "THREAD: binding A FAILED\n"
        );

        goto failure;
    }


    if (
        thread_b->process !=
        process_b
    )
    {
        serial_write_string(
            "THREAD: binding B FAILED\n"
        );

        goto failure;
    }


    /*
     * Entry.
     */

    if (
        thread_a->entry !=
        (void (*)(void))
        (uintptr_t)
        process_a->entry_point
    )
    {
        serial_write_string(
            "THREAD: entry A FAILED\n"
        );

        goto failure;
    }


    if (
        thread_b->entry !=
        (void (*)(void))
        (uintptr_t)
        process_b->entry_point
    )
    {
        serial_write_string(
            "THREAD: entry B FAILED\n"
        );

        goto failure;
    }


    /*
     * Context.
     */

    if (
        thread_a->context == 0 ||
        thread_b->context == 0
    )
    {
        serial_write_string(
            "THREAD: context initialization FAILED\n"
        );

        goto failure;
    }


    /*
     * Kernel stack isolation.
     */

    if (
        thread_a->kernel_stack.virtual_top ==
        thread_b->kernel_stack.virtual_top
    )
    {
        serial_write_string(
            "THREAD: stack isolation FAILED\n"
        );

        goto failure;
    }


    /*
     * Kernel stacks must be accessible through both process
     * address spaces.  This covers the case where the address
     * spaces predate dynamic KSTACK allocation.
     */

    if (
        vmm_virt_to_phys_in_space(
            process_b->address_space->pml4_physical,
            thread_a->kernel_stack.virtual_base
        ) != thread_a->kernel_stack.physical_pages[0] ||
        vmm_virt_to_phys_in_space(
            process_a->address_space->pml4_physical,
            thread_b->kernel_stack.virtual_base
        ) != thread_b->kernel_stack.physical_pages[0]
    )
    {
        serial_write_string(
            "THREAD: shared kernel stack mapping FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "THREAD: shared kernel stack mapping -> OK\n"
    );


    /*
     * Current A.
     */

    if (
        thread_set_current(
            thread_a
        ) != 0
    )
    {
        serial_write_string(
            "THREAD: current A FAILED\n"
        );

        goto failure;
    }


    if (
        thread_current() !=
        thread_a
    )
    {
        serial_write_string(
            "THREAD: current A lookup FAILED\n"
        );

        goto failure;
    }


    /*
     * Current B.
     */

    if (
        thread_set_current(
            thread_b
        ) != 0
    )
    {
        serial_write_string(
            "THREAD: current B FAILED\n"
        );

        goto failure;
    }


    if (
        thread_current() !=
        thread_b
    )
    {
        serial_write_string(
            "THREAD: current B lookup FAILED\n"
        );

        goto failure;
    }


    if (
        thread_a->state !=
        THREAD_READY
    )
    {
        serial_write_string(
            "THREAD: previous state FAILED\n"
        );

        goto failure;
    }


    if (
        thread_b->state !=
        THREAD_RUNNING
    )
    {
        serial_write_string(
            "THREAD: state B FAILED\n"
        );

        goto failure;
    }


    /*
     * CPU affinity.
     *
     * Verify valid masks, getter/setter behavior,
     * CPU permission checks, and invalid inputs.
     */

    if (
        thread_set_affinity(
            thread_a,
            0x1ULL
        ) != 0
    )
    {
        serial_write_string(
            "THREAD: affinity CPU0 set FAILED\n"
        );

        goto failure;
    }

    if (
        thread_get_affinity(
            thread_a
        ) != 0x1ULL
    )
    {
        serial_write_string(
            "THREAD: affinity CPU0 get FAILED\n"
        );

        goto failure;
    }

    if (
        !thread_can_run_on_cpu(
            thread_a,
            0
        ) ||
        thread_can_run_on_cpu(
            thread_a,
            1
        )
    )
    {
        serial_write_string(
            "THREAD: affinity CPU permission FAILED\n"
        );

        goto failure;
    }

    if (
        thread_can_run_on_cpu(
            thread_a,
            64
        )
    )
    {
        serial_write_string(
            "THREAD: affinity invalid CPU FAILED\n"
        );

        goto failure;
    }

    if (
        thread_set_affinity(
            thread_a,
            0
        ) == 0
    )
    {
        serial_write_string(
            "THREAD: affinity zero mask FAILED\n"
        );

        goto failure;
    }

    if (
        thread_set_affinity(
            thread_b,
            0xFULL
        ) != 0 ||
        thread_get_affinity(
            thread_b
        ) != 0xFULL
    )
    {
        serial_write_string(
            "THREAD: affinity multi-CPU FAILED\n"
        );

        goto failure;
    }

    if (
        !thread_can_run_on_cpu(thread_b, 0) ||
        !thread_can_run_on_cpu(thread_b, 1) ||
        !thread_can_run_on_cpu(thread_b, 2) ||
        !thread_can_run_on_cpu(thread_b, 3) ||
        thread_can_run_on_cpu(thread_b, 64)
    )
    {
        serial_write_string(
            "THREAD: affinity multi-CPU permission FAILED\n"
        );

        goto failure;
    }

    serial_write_string(
        "THREAD: CPU affinity -> OK\n"
    );


    /*
     * Clear current.
     */

    if (
        thread_clear_current() != 0
    )
    {
        serial_write_string(
            "THREAD: clear current FAILED\n"
        );

        goto failure;
    }


    if (
        thread_current() != 0
    )
    {
        serial_write_string(
            "THREAD: current pointer FAILED\n"
        );

        goto failure;
    }


    /*
     * Cleanup.
     */

    if (
        thread_destroy(
            thread_a
        ) != 0
    )
    {
        serial_write_string(
            "THREAD: destroy A FAILED\n"
        );

        return -1;
    }


    if (
        thread_destroy(
            thread_b
        ) != 0
    )
    {
        serial_write_string(
            "THREAD: destroy B FAILED\n"
        );

        return -1;
    }


    if (
        process_destroy(
            process_a
        ) != 0
    )
    {
        serial_write_string(
            "THREAD: process A cleanup FAILED\n"
        );

        return -1;
    }


    if (
        process_destroy(
            process_b
        ) != 0
    )
    {
        serial_write_string(
            "THREAD: process B cleanup FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "THREAD: self-test OK\n"
    );


    return 0;


failure:

    thread_clear_current();


    if (
        thread_a != 0 &&
        thread_a->state !=
            THREAD_UNUSED
    )
    {
        thread_destroy(
            thread_a
        );
    }


    if (
        thread_b != 0 &&
        thread_b->state !=
            THREAD_UNUSED
    )
    {
        thread_destroy(
            thread_b
        );
    }


    if (
        process_a != 0 &&
        process_a->state !=
            PROCESS_UNUSED
    )
    {
        process_destroy(
            process_a
        );
    }


    if (
        process_b != 0 &&
        process_b->state !=
            PROCESS_UNUSED
    )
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
