#ifndef THREAD_H
#define THREAD_H

#include <stdint.h>

#include "process.h"
#include "context.h"
#include "kstack.h"


/*
 * ============================================================
 * Thread configuration
 * ============================================================
 */

#define THREAD_MAX 64ULL


/*
 * ============================================================
 * Thread states
 * ============================================================
 */

#define THREAD_UNUSED   0ULL
#define THREAD_READY    1ULL
#define THREAD_RUNNING  2ULL
#define THREAD_BLOCKED  3ULL
#define THREAD_ZOMBIE   4ULL


/*
 * ============================================================
 * Thread structure
 * ============================================================
 *
 * The saved CPU frame always resides at the top of this thread's kernel
 * stack.  The IRQ epilogue restores it directly and returns with IRETQ.
 */

typedef struct
{
    /*
     * Unique thread identifier.
     */
    uint64_t tid;

    /*
     * Thread state.
     */
    uint64_t state;

    /*
     * Owning process.
     */
    process_t *process;

    kernel_stack_t kernel_stack;
    cpu_context_t *context;
    void (*entry)(void);

} thread_t;


/*
 * ============================================================
 * Thread Manager
 * ============================================================
 */

void thread_init(void);


/*
 * Create a thread belonging to a process.
 */
thread_t *thread_create(
    process_t *process
);


/*
 * Destroy a thread.
 */
int thread_destroy(
    thread_t *thread
);


/*
 * Find thread by TID.
 */
thread_t *thread_get(
    uint64_t tid
);


/*
 * Return current thread.
 */
thread_t *thread_current(void);


/*
 * Select current thread.
 *
 * This only changes the logical current thread.  Scheduling from an IRQ
 * performs the actual stack/register switch.
 */
int thread_set_current(
    thread_t *thread
);


/*
 * Clear current thread.
 */
int thread_clear_current(void);


/*
 * Thread Manager self-test.
 */
int thread_self_test(void);

#endif
