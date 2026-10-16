#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdint.h>

#include "context.h"
#include "thread.h"

/**
 * ============================================================
 * Scheduler switch result
 * ============================================================
 *
 * Returned to the IRQ layer.
 *
 * SysV AMD64 ABI:
 *
 *     RAX = target CPU context
 *     RDX = target CR3
 *
 * context_switch_from_irq() consumes both values.
 *
 * IMPORTANT:
 *
 *     Do NOT add CR3 to cpu_context_t.
 *
 * ============================================================
 */

typedef struct
{
    cpu_context_t *context;
    uint64_t cr3;

} scheduler_switch_t;


/**
 * ============================================================
 * Scheduler
 * ============================================================
 */

/**
 * Initialize scheduler state for the current CPU.
 */
void scheduler_init(void);


/**
 * ============================================================
 * Thread insertion
 * ============================================================
 */

/**
 * Add a READY thread to the current CPU runqueue.
 *
 * The thread must:
 *
 *     - be non-NULL
 *     - not be idle
 *     - be THREAD_READY
 *     - have affinity for the current CPU
 *
 * Returns:
 *
 *      0 = success
 *     -1 = failure
 */
int scheduler_add_thread(
    thread_t *thread
);


/**
 * Add a READY thread to a specific CPU runqueue.
 *
 * This is the SMP version of scheduler_add_thread().
 *
 * The target CPU must:
 *
 *     - exist
 *     - be present
 *     - be online
 *
 * The thread must:
 *
 *     - be non-NULL
 *     - not be idle
 *     - be THREAD_READY
 *     - have affinity for the target CPU
 *
 * The target CPU runqueue is protected by its own
 * per-CPU runqueue lock.
 *
 * Returns:
 *
 *      0 = success
 *     -1 = failure
 */
int scheduler_add_thread_cpu(
    thread_t *thread,
    uint32_t cpu_id
);


/**
 * ============================================================
 * Thread removal
 * ============================================================
 */

/**
 * Remove a thread from the current CPU runqueue.
 *
 * The currently running thread cannot be removed through
 * this interface.
 *
 * Returns:
 *
 *      0 = success
 *     -1 = failure
 */
int scheduler_remove_thread(
    thread_t *thread
);

/**
 * Remove a thread from a specific CPU runqueue.
 *
 * SMP version of scheduler_remove_thread().
 */
int scheduler_remove_thread_cpu(
    thread_t *thread,
    uint32_t cpu_id
);


/**
 * ============================================================
 * Thread migration
 * ============================================================
 */

/**
 * Migrate a READY thread between two CPU runqueues.
 *
 * The source and destination locks are acquired in CPU-ID order.
 * If destination insertion fails, the source insertion is rolled back.
 */
int scheduler_migrate_thread(
    thread_t *thread,
    uint32_t from_cpu_id,
    uint32_t to_cpu_id
);


/**
 * ============================================================
 * Current / next
 * ============================================================
 */

/**
 * Return the current thread on the current CPU.
 */
thread_t *scheduler_current(void);


/**
 * Select the next runnable thread from the current CPU
 * runqueue.
 *
 * Returns:
 *
 *     thread pointer = runnable thread
 *     NULL           = no runnable workload thread
 */
thread_t *scheduler_next(void);


/**
 * ============================================================
 * Scheduler tick
 * ============================================================
 *
 * Called from the per-CPU LAPIC timer IRQ.
 *
 * Steps:
 *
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
 */
scheduler_switch_t scheduler_tick(
    cpu_context_t *current_frame
);


/**
 * ============================================================
 * Thread blocking
 * ============================================================
 */

/**
 * Block the currently running workload thread.
 *
 * Transition:
 *
 *     RUNNING -> BLOCKED
 *
 * The thread is removed from the current CPU runqueue.
 *
 * The idle thread cannot be blocked.
 *
 * Returns:
 *
 *      0 = success
 *     -1 = failure
 */
int scheduler_block_current(void);


/**
 * ============================================================
 * Voluntary context switch / reschedule next
 * ============================================================
 *
 * Selects the next runnable thread (or idle fallback), updates
 * thread_set_current(), and returns the switch descriptor:
 *
 *     RAX = target context
 *     RDX = target CR3
 */
scheduler_switch_t scheduler_schedule_next(void);


/**
 * ============================================================
 * Thread waking
 * ============================================================
 */

/**
 * Wake a blocked thread onto the current CPU.
 *
 * Transition:
 *
 *     BLOCKED -> READY
 *
 * The thread must have affinity for the current CPU.
 *
 * This function is intended for local CPU wakeups.
 *
 * Returns:
 *
 *      0 = success
 *     -1 = failure
 */
int scheduler_wake_thread(
    thread_t *thread
);


/**
 * Wake a blocked thread onto a specific CPU.
 *
 * SMP version of scheduler_wake_thread().
 *
 * Transition:
 *
 *     BLOCKED -> READY
 *
 * The thread is inserted into the target CPU's runqueue.
 *
 * This function may be called by another CPU.
 *
 * Example:
 *
 *     CPU1
 *       |
 *       | wake_thread_cpu(A, 0)
 *       v
 *     CPU0 runqueue
 *
 * The target CPU runqueue is protected by its per-CPU
 * runqueue lock.
 *
 * Returns:
 *
 *      0 = success
 *     -1 = failure
 */
int scheduler_wake_thread_cpu(
    thread_t *thread,
    uint32_t cpu_id
);


/**
 * ============================================================
 * CPU utilization
 * ============================================================
 */

/**
 * Return scheduler-based CPU load percentage for the
 * current CPU.
 *
 * Formula:
 *
 *     busy / (busy + idle) * 100
 */
uint64_t scheduler_cpu_load_percent(void);


/**
 * ============================================================
 * Per-CPU Deferred Reaper
 * ============================================================
 */
void scheduler_reap_zombie(void);


/**
 * ============================================================
 * Remote Reschedule IPI (Vector 50)
 * ============================================================
 */

void reschedule_irq_handler(void);

scheduler_switch_t scheduler_reschedule_eval(
    cpu_context_t *current_frame
);

void scheduler_notify_reschedule(
    void *target_cpu,
    thread_t *woken_thread
);

int scheduler_send_reschedule_ipi(
    uint32_t cpu_id
);

#endif

