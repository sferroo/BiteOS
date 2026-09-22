#include "scheduler.h"

#include <stdint.h>

#include "address_space.h"
#include "process.h"
#include "serial.h"
#include "runqueue.h"
#include "cpu.h"
#include "spinlock.h"
#include "smp.h"


/**
 * ============================================================
 * Forward declarations
 * ============================================================
 */

static void scheduler_panic(
    const char *reason
);

static void scheduler_debug_u64(
    uint64_t value
);

static void scheduler_debug_hex64(
    uint64_t value
);

static void scheduler_debug_thread(
    const char *prefix,
    const thread_t *thread
);

static int scheduler_context_in_stack(
    const cpu_context_t *context,
    const kernel_stack_t *stack
);

static void scheduler_debug_context_switch(
    const thread_t *current,
    const cpu_context_t *current_frame,
    const thread_t *next
);

static void scheduler_verify_current_cr3(
    const thread_t *thread
);


/**
 * ============================================================
 * Debug decimal
 * ============================================================
 */

static void scheduler_debug_u64(
    uint64_t value
)
{
    serial_write_u64_locked(value);
}



/**
 * ============================================================
 * Debug thread
 * ============================================================
 */

static void scheduler_debug_thread(
    const char *prefix,
    const thread_t *thread
)
{
    serial_write_string_locked(prefix);

    if (thread == 0)
    {
        serial_write_string_locked("NULL");
        return;
    }

    serial_write_string_locked("TID=");
    scheduler_debug_u64(thread->tid);
    serial_write_string_locked(" state=");
    scheduler_debug_u64((uint64_t)thread->state);
    serial_write_string_locked(" priority=");
    scheduler_debug_u64((uint64_t)thread->priority);
}



/**
 * ============================================================
 * Debug hexadecimal
 * ============================================================
 */

static void scheduler_debug_hex64(
    uint64_t value
)
{
    serial_write_hex64_locked(value);
}



/**
 * ============================================================
 * Context / kernel stack validation
 * ============================================================
 */

static int scheduler_context_in_stack(
    const cpu_context_t *context,
    const kernel_stack_t *stack
)
{
    if (context == 0 ||
        stack == 0 ||
        !stack->active)
    {
        return 0;
    }

    uint64_t address =
        (uint64_t)(uintptr_t)context;

    return address >=
               stack->virtual_base &&
           address <=
               stack->virtual_top -
               sizeof(cpu_context_t);
}


/**
 * ============================================================
 * Context switch debug
 * ============================================================
 */

static void scheduler_debug_context_switch(
    const thread_t *current,
    const cpu_context_t *current_frame,
    const thread_t *next
)
{
    if (next == 0)
        return;

    uint64_t flags = serial_lock_begin();

    serial_write_string_locked("[SCHED] old RSP = ");
    scheduler_debug_hex64((uint64_t)(uintptr_t)current_frame);
    serial_write_string_locked(" new RSP = ");
    scheduler_debug_hex64((uint64_t)(uintptr_t)next->context);
    serial_write_string_locked(" target KSTACK=[");
    scheduler_debug_hex64(next->kernel_stack.virtual_base);
    serial_write_string_locked(",");
    scheduler_debug_hex64(next->kernel_stack.virtual_top);
    serial_write_string_locked("]\n");

    if (current != 0 && !scheduler_context_in_stack(current_frame, &current->kernel_stack))
    {
        serial_lock_end(flags);
        scheduler_panic("Current IRQ frame outside kernel stack");
    }

    if (!scheduler_context_in_stack(next->context, &next->kernel_stack))
    {
        serial_lock_end(flags);
        scheduler_panic("Target context outside kernel stack");
    }

    serial_write_string_locked("[SCHED] KSTACK CHECK -> OK\n");
    serial_lock_end(flags);
}



/**
 * ============================================================
 * Scheduler panic
 * ============================================================
 */

static void scheduler_panic(
    const char *reason
)
{
    __asm__ __volatile__(
        "cli"
    );

    serial_write_string(
        "\n"
        "========================================\n"
        "!!! KERNEL PANIC !!!\n"
        "========================================\n"
        "Component: Scheduler\n"
        "Reason: "
    );

    serial_write_string(
        reason
    );

    serial_write_string(
        "\n"
        "========================================\n"
    );

    for (;;)
    {
        __asm__ __volatile__(
            "hlt"
        );
    }
}


/**
 * ============================================================
 * CR3 verification
 * ============================================================
 */

static void scheduler_verify_current_cr3(
    const thread_t *thread
)
{
    if (thread == 0)
        return;

    if (thread->process == 0)
    {
        scheduler_panic(
            "Current thread has no process"
        );
    }

    address_space_t *space =
        thread->process->address_space;

    if (space == 0)
    {
        scheduler_panic(
            "Current thread has no address space"
        );
    }

    uint64_t actual_cr3;

    __asm__ __volatile__(
        "mov %%cr3, %0"
        : "=r"(actual_cr3)
        :
        : "memory"
    );

    uint64_t expected_cr3 =
        space->pml4_physical &
        0x000FFFFFFFFFF000ULL;

    uint64_t serial_flags = serial_lock_begin();

    serial_write_string_locked("[CR3] TID=");
    scheduler_debug_u64(thread->tid);
    serial_write_string_locked(" expected=");
    scheduler_debug_hex64(expected_cr3);
    serial_write_string_locked(" actual=");
    scheduler_debug_hex64(actual_cr3);

    if ((actual_cr3 &
         0x000FFFFFFFFFF000ULL) !=
        expected_cr3)
    {
        serial_write_string_locked(" FAIL\n");
        serial_lock_end(serial_flags);
        scheduler_panic(
            "Current CR3 does not match thread address space"
        );
    }

    serial_write_string_locked(" OK\n");
    serial_lock_end(serial_flags);
}


/**
 * ============================================================
 * Scheduler initialization
 * ============================================================
 */

void scheduler_init(void)
{
    /**
     * Get the CPU currently executing the kernel.
     */

    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
    {
        scheduler_panic(
            "No current CPU"
        );
    }

    /**
     * CPU Manager owns the local runqueue.
     */

    runqueue_init(
        &cpu->runqueue
    );

    /**
     * No thread is running yet.
     */

    cpu->current = 0;

    /**
     * Idle thread must already have been created
     * before scheduler initialization.
     *
     * If it does not exist, scheduler can still
     * operate, but idle fallback will be unavailable.
     */

    if (cpu->idle == 0)
    {
        serial_write_string(
            "Scheduler: idle thread not installed yet\n"
        );
    }

    /**
     * Validate runqueue implementation.
     */

    if (runqueue_self_test() != 0)
    {
        scheduler_panic(
            "Runqueue self-test failed"
        );
    }

    serial_write_string(
        "Scheduler pronto\n"
    );
}


/**
 * ============================================================
 * Add thread
 * ============================================================
 */

int scheduler_add_thread_cpu(
    thread_t *thread,
    uint32_t cpu_id
)
{
    cpu_t *cpu =
        cpu_get((uint64_t)cpu_id);

    if (cpu == 0 ||
        thread == 0)
    {
        return -1;
    }

    if (thread->is_idle)
    {
        return -1;
    }

    if (!cpu->online)
    {
        return -1;
    }

    if (!thread_can_run_on_cpu(
            thread,
            (uint64_t)cpu_id
        ))
    {
        return -1;
    }

    /**
     * Protect this CPU's runqueue. This is required because
     * another CPU may wake a thread directly onto this queue.
     */

    uint64_t flags =
        spin_lock_irqsave(
            &cpu->runqueue_lock
        );

    int result =
        runqueue_add(
            &cpu->runqueue,
            thread
        );

    spin_unlock_irqrestore(
        &cpu->runqueue_lock,
        flags
    );

    return result;
}

int scheduler_add_thread(
    thread_t *thread
)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
    {
        return -1;
    }

    return scheduler_add_thread_cpu(
        thread,
        (uint32_t)cpu->id
    );
}


/**
 * ============================================================
 * Remove thread
 * ============================================================
 */

int scheduler_remove_thread(
    thread_t *thread
)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0 ||
        thread == 0)
    {
        return -1;
    }

    if (thread->is_idle)
    {
        return -1;
    }

    if (thread == cpu->current)
    {
        return -1;
    }

    uint64_t flags =
        spin_lock_irqsave(
            &cpu->runqueue_lock
        );

    int result =
        runqueue_remove(
            &cpu->runqueue,
            thread
        );

    spin_unlock_irqrestore(
        &cpu->runqueue_lock,
        flags
    );

    return result;
}


/**
 * ============================================================
 * Current thread
 * ============================================================
 */

thread_t *scheduler_current(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return 0;

    return cpu->current;
}


/**
 * ============================================================
 * Next thread
 * ============================================================
 */

thread_t *scheduler_next(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return 0;

    /**
     * Idle remains outside the normal runqueue.
     * Never keep this lock across a context switch.
     */

    uint64_t flags =
        spin_lock_irqsave(
            &cpu->runqueue_lock
        );

    thread_t *next =
        runqueue_next(
            &cpu->runqueue
        );

    spin_unlock_irqrestore(
        &cpu->runqueue_lock,
        flags
    );

    return next;
}


/**
 * ============================================================
 * Scheduler tick
 * ============================================================
 *
 * Called from the per-CPU LAPIC timer IRQ (vector 48).
 *
 * Steps:
 *
 *     0. verify scheduler startup gate
 *     1. identify current CPU
 *     2. account CPU activity
 *     3. verify current CR3
 *     4. save current context
 *     5. make current thread READY
 *     6. select next runnable thread
 *     7. fall back to idle if necessary
 *     8. validate target
 *     9. update logical process/thread
 *    10. calculate target CR3
 *    11. commit CPU-local state
 *    12. return context + CR3
 *
 * ABI:
 *
 *     RAX = target context
 *     RDX = target CR3
 *
 * ============================================================
 */

scheduler_switch_t scheduler_tick(
    cpu_context_t *current_frame
)
{
    scheduler_switch_t no_switch =
    {
        .context = 0,
        .cr3 = 0
    };

    /**
     * ========================================================
     * Scheduler startup gate
     * ========================================================
     *
     * The BSP still needs to complete its own boot sequence
     * (LAPIC timer self-test, thread creation, affinity setup)
     * before ANY CPU is allowed to act on a LAPIC timer IRQ as
     * a scheduling event.
     *
     * Without this guard, a LAPIC timer IRQ arriving during
     * kernel_main()'s own self-test can trigger a real context
     * switch away from kernel_main() itself, which is not a
     * schedulable thread and therefore never resumes.
     *
     * kernel_main() calls smp_scheduler_set_ready() only after
     * scheduler test threads exist and both LAPIC timers are
     * running in their final, periodic configuration.
     */

    if (!smp_scheduler_is_ready())
    {
        return no_switch;
    }

    /**
     * ========================================================
     * Current CPU
     * ========================================================
     */

    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
    {
        scheduler_panic(
            "scheduler_tick without current CPU"
        );
    }

    /**
     * ========================================================
     * Telemetry
     * ========================================================
     */

    cpu->scheduler_ticks++;

    /**
     * ========================================================
     * Current thread
     * ========================================================
     */

    thread_t *running_thread =
        cpu->current;

    /**
     * ========================================================
     * CPU utilization accounting
     * ========================================================
     *
     * Every scheduler tick represents one scheduler interval.
     *
     * Idle thread:
     *
     *     idle_ticks++
     *
     * Normal thread:
     *
     *     busy_ticks++
     *
     * This gives us real data for future CPU LOAD.
     */

    if (running_thread != 0 &&
        running_thread == cpu->idle)
    {
        cpu->idle_ticks++;
    }
    else if (running_thread != 0)
    {
        cpu->busy_ticks++;
    }

    /**
     * ========================================================
     * CR3 invariant
     * ========================================================
     */

    if (running_thread != 0)
    {
        scheduler_verify_current_cr3(
            running_thread
        );
    }

    /**
     * ========================================================
     * Tick debug
     * ========================================================
     */

    uint64_t serial_flags = serial_lock_begin();

    serial_write_string_locked("\n[SCHED] tick=");
    scheduler_debug_u64(cpu->scheduler_ticks);
    serial_write_string_locked(" CPU=");
    scheduler_debug_u64(cpu->id);
    serial_write_string_locked("\n");
    scheduler_debug_thread("[SCHED] current: ", running_thread);
    serial_write_string_locked("\n");

    serial_lock_end(serial_flags);

    /**
     * ========================================================
     * Save current context
     * ========================================================
     */

    if (running_thread != 0 &&
        current_frame != 0)
    {
        /**
         * The IRQ frame must belong to the current
         * thread's kernel stack.
         */

        if (!scheduler_context_in_stack(
                current_frame,
                &running_thread->kernel_stack
            ))
        {
            scheduler_panic(
                "Current IRQ frame outside kernel stack"
            );
        }

        /**
         * Save interrupted CPU state.
         */

        running_thread->context =
            current_frame;

        /**
         * Expired time slice.
         *
         * Idle is also temporarily marked READY here.
         * It is NOT inserted into the runqueue.
         */

        if (running_thread->state ==
            THREAD_RUNNING)
        {
            running_thread->state =
                THREAD_READY;
        }
    }

    /**
     * ========================================================
     * Select next thread
     * ========================================================
     */

    thread_t *next =
        scheduler_next();

    serial_flags = serial_lock_begin();
    scheduler_debug_thread("[SCHED] next: ", next);
    serial_write_string_locked("\n");
    serial_lock_end(serial_flags);

    /**
     * ========================================================
     * No normal READY thread
     * ========================================================
     */

    if (next == 0)
    {
        /**
         * If the current thread is a normal workload thread,
         * keep it running.
         *
         * This preserves the existing behavior when a single
         * workload thread is the only runnable thread.
         */

        if (running_thread != 0 &&
            running_thread != cpu->idle &&
            running_thread->state ==
                THREAD_READY)
        {
            running_thread->state =
                THREAD_RUNNING;

            cpu->no_switches++;

            serial_write_string(
                "[SCHED] no READY thread -> keep current\n"
            );

            return no_switch;
        }

        /**
         * ====================================================
         * Idle fallback
         * ====================================================
         *
         * There is no normal runnable workload.
         *
         * CPU must therefore execute its dedicated idle
         * thread.
         */

        if (cpu->idle != 0)
        {
            next =
                cpu->idle;

            if (running_thread != cpu->idle)
            {
                serial_write_string(
                    "[SCHED] no runnable workload -> IDLE\n"
                );
            }
        }
        else
        {
            /**
             * Safety fallback for a scheduler that has been
             * started without an idle thread.
             */

            cpu->no_switches++;

            serial_write_string(
                "[SCHED] no runnable thread and no IDLE\n"
            );

            return no_switch;
        }
    }

    /**
     * ========================================================
     * Same thread
     * ========================================================
     */

    if (next == running_thread)
    {
        next->state =
            THREAD_RUNNING;

        cpu->no_switches++;

        if (next != cpu->idle)
        {
            serial_write_string(
                "[SCHED] same thread -> no switch\n"
            );
        }

        return no_switch;
    }

    /**
     * ========================================================
     * Validate target thread
     * ========================================================
     */

    if (next->process == 0)
    {
        scheduler_panic(
            "Target thread has no process"
        );
    }

    if (next->context == 0)
    {
        scheduler_panic(
            "Target thread has no context"
        );
    }

    if (!scheduler_context_in_stack(
            next->context,
            &next->kernel_stack
        ))
    {
        scheduler_panic(
            "Target context outside kernel stack"
        );
    }

    /**
     * ========================================================
     * Validate target affinity
     * ========================================================
     *
     * This is particularly important for the idle thread.
     *
     * For normal threads, affinity enforcement will become
     * more complete in the next scheduler phase.
     */

    if (!thread_can_run_on_cpu(
            next,
            cpu->id
        ))
    {
        scheduler_panic(
            "Target thread is not allowed on current CPU"
        );
    }

    /**
     * ========================================================
     * Validate target address space
     * ========================================================
     */

    address_space_t *next_space =
        next->process->address_space;

    if (next_space == 0)
    {
        scheduler_panic(
            "Target thread has no address space"
        );
    }

    if (next_space->pml4_physical == 0)
    {
        scheduler_panic(
            "Target address space has invalid PML4"
        );
    }

    /**
     * ========================================================
     * Logical process selection
     * ========================================================
     *
     * process_set_current() changes the logical process.
     *
     * The hardware CR3 switch is performed by the assembly
     * context-switch path.
     */

    if (process_set_current(
            next->process
        ) != 0)
    {
        scheduler_panic(
            "process_set_current failed"
        );
    }

    /**
     * ========================================================
     * Logical thread selection
     * ========================================================
     *
     * thread_set_current() updates:
     *
     *     - logical current thread
     *     - TSS.RSP0
     *
     * CPU-local current is committed below.
     */

    if (thread_set_current(
            next
        ) != 0)
    {
        scheduler_panic(
            "thread_set_current failed"
        );
    }

    /**
     * ========================================================
     * Debug context switch
     * ========================================================
     */

    scheduler_debug_context_switch(
        running_thread,
        current_frame,
        next
    );

    /**
     * ========================================================
     * Calculate target CR3
     * ========================================================
     */

    uint64_t target_cr3 =
        next_space->pml4_physical &
        0x000FFFFFFFFFF000ULL;

    /**
     * ========================================================
     * Commit CPU-local scheduler state
     * ========================================================
     */

    cpu->current =
        next;

    cpu->current->state =
        THREAD_RUNNING;

    /**
     * ========================================================
     * Context-switch telemetry
     * ========================================================
     */

    cpu->context_switches++;

    /**
     * ========================================================
     * Debug result
     * ========================================================
     */

    serial_flags = serial_lock_begin();
    serial_write_string_locked("[SCHED] CPU=");
    scheduler_debug_u64(cpu->id);
    serial_write_string_locked(" switch TID=");
    scheduler_debug_u64(next->tid);
    serial_write_string_locked(" CR3=");
    scheduler_debug_hex64(target_cr3);
    serial_write_string_locked("\n");
    serial_lock_end(serial_flags);

    /**
     * ========================================================
     * Return switch descriptor
     * ========================================================
     *
     * SysV AMD64:
     *
     *     RAX = context
     *     RDX = CR3
     */

    scheduler_switch_t result =
    {
        .context = next->context,
        .cr3 = target_cr3
    };

    serial_write_string(
        "[SCHED] returning switch\n"
    );

    return result;
}


/**
 * ============================================================
 * Block current thread
 * ============================================================
 *
 * Transition:
 *
 *     RUNNING -> BLOCKED
 *
 * The current workload thread is removed from the
 * normal runqueue.
 *
 * The idle thread cannot be blocked.
 *
 * ============================================================
 */

int scheduler_block_current(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
    {
        return -1;
    }

    thread_t *current =
        cpu->current;

    if (current == 0)
    {
        serial_write_string(
            "[SCHED] block: no current thread\n"
        );
        return -1;
    }

    if (current == cpu->idle ||
        current->is_idle)
    {
        serial_write_string(
            "[SCHED] block: cannot block IDLE\n"
        );
        return -1;
    }

    if (current->state != THREAD_RUNNING)
    {
        serial_write_string(
            "[SCHED] block: current thread not RUNNING\n"
        );
        return -1;
    }

    if (!current->runqueue_linked)
    {
        serial_write_string(
            "[SCHED] block: current thread not in runqueue\n"
        );
        return -1;
    }

    uint64_t flags =
        spin_lock_irqsave(
            &cpu->runqueue_lock
        );

    int remove_result =
        runqueue_remove(
            &cpu->runqueue,
            current
        );

    spin_unlock_irqrestore(
        &cpu->runqueue_lock,
        flags
    );

    if (remove_result != 0)
    {
        serial_write_string(
            "[SCHED] block: runqueue removal FAILED\n"
        );
        return -1;
    }

    current->state =
        THREAD_BLOCKED;

    serial_write_string(
        "[SCHED] current thread -> BLOCKED\n"
    );

    return 0;
}


/**
 * ============================================================
 * Wake blocked thread
 * ============================================================
 *
 * Transition:
 *
 *     BLOCKED -> READY
 *
 * The thread is inserted into the target CPU's runqueue.
 *
 * ============================================================
 */

int scheduler_wake_thread_cpu(
    thread_t *thread,
    uint32_t cpu_id
)
{
    cpu_t *cpu =
        cpu_get((uint64_t)cpu_id);

    if (cpu == 0 ||
        thread == 0)
    {
        return -1;
    }

    if (thread->state != THREAD_BLOCKED)
    {
        serial_write_string(
            "[SCHED] wake: thread is not BLOCKED\n"
        );
        return -1;
    }

    if (thread->runqueue_linked)
    {
        serial_write_string(
            "[SCHED] wake: thread already in runqueue\n"
        );
        return -1;
    }

    if (!thread_can_run_on_cpu(
            thread,
            cpu->id
        ))
    {
        serial_write_string(
            "[SCHED] wake: affinity mismatch\n"
        );
        return -1;
    }

    /**
     * The state transition is done before insertion because
     * runqueue_add() accepts only THREAD_READY.
     */

    thread->state =
        THREAD_READY;

    uint64_t flags =
        spin_lock_irqsave(
            &cpu->runqueue_lock
        );

    int add_result =
        runqueue_add(
            &cpu->runqueue,
            thread
        );

    spin_unlock_irqrestore(
        &cpu->runqueue_lock,
        flags
    );

    if (add_result != 0)
    {
        thread->state =
            THREAD_BLOCKED;

        serial_write_string(
            "[SCHED] wake: runqueue insertion FAILED\n"
        );
        return -1;
    }

    serial_write_string(
        "[SCHED] blocked thread -> READY\n"
    );

    return 0;
}

int scheduler_wake_thread(
    thread_t *thread
)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
    {
        return -1;
    }

    return scheduler_wake_thread_cpu(
        thread,
        (uint32_t)cpu->id
    );
}


/**
 * ============================================================
 * CPU utilization
 * ============================================================
 *
 * Scheduler-tick based CPU utilization:
 *
 *     busy / (busy + idle) * 100
 *
 * Returns a whole-number percentage.
 */

uint64_t scheduler_cpu_load_percent(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return 0;

    uint64_t total =
        cpu->busy_ticks +
        cpu->idle_ticks;

    if (total == 0)
        return 0;

    return
        (cpu->busy_ticks * 100ULL) /
        total;
}