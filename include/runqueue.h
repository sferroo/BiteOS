#ifndef RUNQUEUE_H
#define RUNQUEUE_H

#include <stdint.h>

#include "thread.h"


/*
 * ============================================================
 * Configuration
 * ============================================================
 */

#define RUNQUEUE_PRIORITY_LEVELS 64ULL


/*
 * ============================================================
 * Runqueue
 * ============================================================
 *
 * BiteOS scheduler runqueue.
 *
 * Architecture:
 *
 *     priority_bitmap
 *
 *     bit 0  -> priority 0
 *     bit 1  -> priority 1
 *     ...
 *     bit 63 -> priority 63
 *
 *
 * Every priority level owns an intrusive circular
 * doubly-linked list.
 *
 *
 * Selection:
 *
 *     highest_priority =
 *         __builtin_ctzll(priority_bitmap)
 *
 *
 * Since priority 0 is the highest priority, the least
 * significant set bit always represents the highest
 * runnable priority.
 *
 *
 * Complexity:
 *
 *     add       -> O(1)
 *     remove    -> O(1)
 *     selection -> O(1)
 *     RR        -> O(1)
 *
 * ============================================================
 */

typedef struct
{
    /*
     * Head of each priority bucket.
     */

    thread_t *heads[
        RUNQUEUE_PRIORITY_LEVELS
    ];


    /*
     * Tail of each priority bucket.
     */

    thread_t *tails[
        RUNQUEUE_PRIORITY_LEVELS
    ];


    /*
     * Runnable priority bitmap.
     *
     * Bit N is set when priority N contains
     * at least one runnable thread.
     */

    uint64_t priority_bitmap;


    /*
     * Total number of threads in the runqueue.
     */

    uint64_t count;

} runqueue_t;


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

void runqueue_init(
    runqueue_t *queue
);


/*
 * ============================================================
 * Thread insertion
 * ============================================================
 *
 * Thread must be:
 *
 *     THREAD_READY
 *
 * and must not already be linked.
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

int runqueue_add(
    runqueue_t *queue,
    thread_t *thread
);


/*
 * ============================================================
 * Thread removal
 * ============================================================
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

int runqueue_remove(
    runqueue_t *queue,
    thread_t *thread
);


/*
 * ============================================================
 * Scheduler selection
 * ============================================================
 *
 * Returns the highest-priority runnable thread.
 *
 * Round-robin is performed inside the selected
 * priority bucket.
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

thread_t *runqueue_next(
    runqueue_t *queue
);


/*
 * ============================================================
 * Statistics / inspection
 * ============================================================
 */


/*
 * Return total number of queued threads.
 *
 * O(1)
 */

uint64_t runqueue_count(
    const runqueue_t *queue
);


/*
 * Compatibility API used by older kernel code.
 *
 * Same result as runqueue_count().
 *
 * O(1)
 */

uint64_t runqueue_total_count(
    const runqueue_t *queue
);


/*
 * Return current priority bitmap.
 *
 * O(1)
 */

uint64_t runqueue_priority_bitmap(
    const runqueue_t *queue
);


/*
 * Count threads inside one priority bucket.
 *
 * This is a diagnostic API and may be O(n).
 *
 * It is NOT used by the scheduler hot path.
 */

uint64_t runqueue_priority_count(
    const runqueue_t *queue,
    uint8_t priority
);


/*
 * ============================================================
 * Tests
 * ============================================================
 */

int runqueue_self_test(void);
int runqueue_stress_self_test(void);


#endif