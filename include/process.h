#ifndef PROCESS_H
#define PROCESS_H

#include <stdint.h>

#include "address_space.h"


/*
 * ============================================================
 * Process configuration
 * ============================================================
 */

#define PROCESS_MAX 256ULL


/*
 * ============================================================
 * Process states
 * ============================================================
 */

#define PROCESS_UNUSED   0ULL
#define PROCESS_READY    1ULL
#define PROCESS_RUNNING  2ULL
#define PROCESS_BLOCKED  3ULL
#define PROCESS_ZOMBIE   4ULL


/*
 * ============================================================
 * Process structure
 * ============================================================
 */

typedef struct
{
    /*
     * Unique process identifier.
     */
    uint64_t pid;

    /*
     * Current process state.
     */
    uint64_t state;

    /*
     * Private virtual address space.
     */
    address_space_t *address_space;

    /*
     * Temporary kernel stack frame.
     *
     * IMPORTANT:
     * This is still physical memory.
     *
     * A proper virtual kernel stack will be introduced
     * before real context switching.
     */
    uint64_t kernel_stack_physical;

    /*
     * Process entry point.
     */
    uint64_t entry_point;

    /*
     * Exit status code on termination.
     */
    int64_t exit_code;

    /*
     * Active thread count.
     */
    uint32_t thread_count;

    /*
     * Flag indicating whether process exit_code has been recorded.
     */
    uint32_t exit_code_set;

} process_t;


/*
 * ============================================================
 * Process Manager
 * ============================================================
 */

void process_init(void);


/*
 * Create a process.
 */
process_t *process_create(
    uint64_t entry_point
);


/*
 * Destroy a process.
 */
int process_destroy(
    process_t *process
);


/*
 * Find process by PID.
 */
process_t *process_get(
    uint64_t pid
);


/*
 * Return current process.
 */
process_t *process_current(void);


/*
 * Select current process.
 *
 * IMPORTANT:
 * This does NOT perform a CPU context switch.
 */
int process_set_current(
    process_t *process
);


/*
 * Clear current process.
 */
int process_clear_current(void);


/*
 * Print process information.
 */
void process_dump(
    process_t *process
);


/*
 * Thread accounting (SMP-safe under process_table_lock).
 */
void process_note_thread_born(
    process_t *process
);

/*
 * Decrement thread_count. When it reaches 0 the process state
 * becomes PROCESS_ZOMBIE. Returns the remaining thread_count.
 */
uint32_t process_note_thread_gone(
    process_t *process
);


/*
 * Process Manager self-test.
 */
int process_self_test(void);

#endif