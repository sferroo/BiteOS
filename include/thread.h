#ifndef THREAD_H
#define THREAD_H

#include <stdint.h>

#include "process.h"
#include "context.h"
#include "kstack.h"


/*
 * ============================================================
 * Configuration
 * ============================================================
 */

#define THREAD_MAX 256ULL


/*
 * ============================================================
 * Thread states
 * ============================================================
 */

typedef enum
{
    THREAD_UNUSED = 0,
    THREAD_READY,
    THREAD_RUNNING,
    THREAD_BLOCKED,
    THREAD_ZOMBIE

} thread_state_t;


/*
 * ============================================================
 * Thread
 * ============================================================
 */

typedef struct thread
{
    /*
     * Thread identifier.
     */

    uint64_t tid;


    /*
     * Scheduler state.
     */

    thread_state_t state;


    /*
     * Owning process.
     */

    process_t *process;


    /*
     * Saved CPU context.
     */

    cpu_context_t *context;


    /*
     * Entry point.
     */

    void (*entry)(void);


    /*
     * Kernel stack.
     */

    kernel_stack_t kernel_stack;

    /*
     * Exit status code on termination.
     */
    int64_t exit_code;


    /*
     * ========================================================
     * Scheduler priority
     * ========================================================
     *
     * 0  = highest
     * 63 = lowest
     */

    uint8_t priority;


    /*
     * ========================================================
     * CPU affinity
     * ========================================================
     *
     * Bit N = thread is allowed to execute on CPU N.
     *
     * Examples:
     *
     * 0x1 = CPU 0
     * 0x2 = CPU 1
     * 0x3 = CPU 0 + CPU 1
     * 0xF = CPU 0-3
     *
     * Phase 4.2 currently uses only CPU 0.
     */

    uint64_t affinity_mask;


    /*
     * ========================================================
     * Idle thread flag
     * ========================================================
     *
     * 0 = normal thread
     * 1 = idle thread
     */

    uint8_t is_idle;


    /*
     * ========================================================
     * Intrusive runqueue links
     * ========================================================
     */

    struct thread *runqueue_next;

    struct thread *runqueue_prev;


    /*
     * 1 when the thread is currently linked
     * into a runqueue.
     */

    uint8_t runqueue_linked;

} thread_t;


/*
 * ============================================================
 * Thread Manager
 * ============================================================
 */

void thread_init(void);


thread_t *thread_create(
    process_t *process
);


int thread_destroy(
    thread_t *thread
);

/*
 * Reaper finish: mark a THREAD_ZOMBIE slot THREAD_UNUSED after
 * kstack reclaim and process accounting. Does not touch
 * thread_count (caller already used process_note_thread_gone).
 */
void thread_reaper_release(
    thread_t *thread
);


thread_t *thread_get(
    uint64_t tid
);


thread_t *thread_current(void);


int thread_set_current(
    thread_t *thread
);


int thread_clear_current(void);


/*
 * ============================================================
 * CPU Affinity
 * ============================================================
 */

/*
 * Set the CPU affinity mask.
 *
 * Returns:
 *
 *  0  = success
 * -1  = invalid thread/mask
 */

int thread_set_affinity(
    thread_t *thread,
    uint64_t affinity_mask
);


/*
 * Get the CPU affinity mask.
 */

uint64_t thread_get_affinity(
    const thread_t *thread
);


/*
 * Check whether a thread can execute on a CPU.
 *
 * Returns:
 *
 *  1 = allowed
 *  0 = not allowed
 */

int thread_can_run_on_cpu(
    const thread_t *thread,
    uint64_t cpu_id
);


/*
 * ============================================================
 * Tests
 * ============================================================
 */

int thread_self_test(void);


#endif