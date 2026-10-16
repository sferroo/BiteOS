#include <stdint.h>

#include "biteos_config.h"
#include "runqueue.h"
#include "serial.h"


/*
 * ============================================================
 * Internal helpers
 * ============================================================
 */


/*
 * Check whether a priority value is valid.
 */

static int priority_valid(
    uint8_t priority
)
{
    return priority <
        RUNQUEUE_PRIORITY_LEVELS;
}


/*
 * ============================================================
 * Priority bitmap helpers
 * ============================================================
 */


/*
 * Mark priority bucket as non-empty.
 */

static void priority_set(
    runqueue_t *queue,
    uint8_t priority
)
{
    queue->priority_bitmap |=
        (1ULL << priority);
}


/*
 * Mark priority bucket as empty.
 */

static void priority_clear(
    runqueue_t *queue,
    uint8_t priority
)
{
    queue->priority_bitmap &=
        ~(1ULL << priority);
}


/*
 * ============================================================
 * Bucket insertion
 * ============================================================
 *
 * Every bucket is a circular doubly-linked list.
 *
 *
 *     HEAD
 *       |
 *       v
 *     +---+     +---+     +---+
 *     | A | <-> | B | <-> | C |
 *     +---+     +---+     +---+
 *       ^                 |
 *       +-----------------+
 *
 *
 * The list is circular:
 *
 *     head->prev == tail
 *     tail->next == head
 *
 * ============================================================
 */

static void bucket_push_tail(
    runqueue_t *queue,
    thread_t *thread
)
{
    uint8_t priority =
        thread->priority;


    thread_t *head =
        queue->heads[priority];


    thread_t *tail =
        queue->tails[priority];


    /*
     * --------------------------------------------------------
     * Empty bucket
     * --------------------------------------------------------
     */

    if (head == 0)
    {
        thread->runqueue_next =
            thread;

        thread->runqueue_prev =
            thread;


        queue->heads[priority] =
            thread;

        queue->tails[priority] =
            thread;


        priority_set(
            queue,
            priority
        );


        return;
    }


    /*
     * --------------------------------------------------------
     * Existing bucket
     * --------------------------------------------------------
     *
     * Before:
     *
     *     tail <-> head
     *
     * After:
     *
     *     tail <-> thread <-> head
     */

    thread->runqueue_next =
        head;

    thread->runqueue_prev =
        tail;


    tail->runqueue_next =
        thread;

    head->runqueue_prev =
        thread;


    queue->tails[priority] =
        thread;
}


/*
 * ============================================================
 * Bucket removal
 * ============================================================
 *
 * Removes a thread directly using its intrusive links.
 *
 * No traversal is performed.
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

static void bucket_remove(
    runqueue_t *queue,
    thread_t *thread
)
{
    uint8_t priority =
        thread->priority;


    thread_t *next =
        thread->runqueue_next;


    thread_t *prev =
        thread->runqueue_prev;


    /*
     * --------------------------------------------------------
     * Single element
     * --------------------------------------------------------
     */

    if (
        next == thread &&
        prev == thread
    )
    {
        queue->heads[priority] =
            0;

        queue->tails[priority] =
            0;


        priority_clear(
            queue,
            priority
        );
    }
    else
    {
        /*
         * ----------------------------------------------------
         * Multiple elements
         * ----------------------------------------------------
         */

        prev->runqueue_next =
            next;

        next->runqueue_prev =
            prev;


        /*
         * Update head.
         */

        if (
            queue->heads[priority] ==
            thread
        )
        {
            queue->heads[priority] =
                next;
        }


        /*
         * Update tail.
         */

        if (
            queue->tails[priority] ==
            thread
        )
        {
            queue->tails[priority] =
                prev;
        }
    }


    /*
     * Detach thread completely.
     */

    thread->runqueue_next =
        0;

    thread->runqueue_prev =
        0;

    thread->runqueue_linked =
        0;
}


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

void runqueue_init(
    runqueue_t *queue
)
{
    if (queue == 0)
        return;


    /*
     * Clear every priority bucket.
     */

    for (
        uint64_t i = 0;
        i < RUNQUEUE_PRIORITY_LEVELS;
        i++
    )
    {
        queue->heads[i] =
            0;

        queue->tails[i] =
            0;
    }


    /*
     * Empty bitmap.
     */

    queue->priority_bitmap =
        0;


    /*
     * Empty queue.
     */

    queue->count =
        0;
}


/*
 * ============================================================
 * Add
 * ============================================================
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
)
{
    if (
        queue == 0 ||
        thread == 0
    )
    {
        return -1;
    }


    /*
     * Validate priority.
     */

    if (
        !priority_valid(
            thread->priority
        )
    )
    {
        return -1;
    }


    /*
     * Do not allow duplicate insertion.
     */

    if (
        thread->runqueue_linked != 0
    )
    {
        return -1;
    }


    /*
     * Only READY threads belong in
     * the runnable queue.
     */

    if (
        thread->state !=
        THREAD_READY
    )
    {
        return -1;
    }


    /*
     * Insert into priority bucket.
     */

    bucket_push_tail(
        queue,
        thread
    );


    /*
     * Mark as linked.
     */

    thread->runqueue_linked =
        1;


    /*
     * Update global count.
     */

    queue->count++;


    return 0;
}


/*
 * ============================================================
 * Remove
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
)
{
    if (
        queue == 0 ||
        thread == 0
    )
    {
        return -1;
    }


    /*
     * Thread must be linked.
     */

    if (
        thread->runqueue_linked == 0
    )
    {
        return -1;
    }


    /*
     * Remove directly.
     */

    bucket_remove(
        queue,
        thread
    );


    /*
     * Prevent underflow.
     */

    if (
        queue->count != 0
    )
    {
        queue->count--;
    }


    return 0;
}


/*
 * ============================================================
 * Select next
 * ============================================================
 *
 * This is the scheduler hot path.
 *
 *
 * Algorithm:
 *
 *
 *     bitmap = priority_bitmap
 *
 *
 *     priority =
 *         ctz(bitmap)
 *
 *
 *     thread =
 *         heads[priority]
 *
 *
 * Since:
 *
 *     0 = highest priority
 *
 * the lowest set bit is the highest
 * runnable priority.
 *
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

thread_t *runqueue_next(
    runqueue_t *queue
)
{
    if (queue == 0)
        return 0;


    /*
     * Read bitmap once.
     *
     * This keeps the hot path compact.
     */

    uint64_t bitmap =
        queue->priority_bitmap;


    /*
     * Nothing runnable.
     */

    if (bitmap == 0)
        return 0;


    /*
     * Find highest priority.
     *
     * GCC/Clang normally lower this to
     * a BSF/CTZ-class instruction on x86-64.
     */

    uint8_t priority =
        (uint8_t)__builtin_ctzll(
            bitmap
        );


    thread_t *thread =
        queue->heads[priority];


    /*
     * Internal consistency check.
     */

    if (thread == 0)
    {
        priority_clear(
            queue,
            priority
        );

        return 0;
    }


    /*
     * --------------------------------------------------------
     * Round-robin rotation
     * --------------------------------------------------------
     *
     * Example:
     *
     *     HEAD
     *       |
     *       v
     *       A -> B -> C
     *       ^         |
     *       +---------+
     *
     *
     * After selecting A:
     *
     *     HEAD
     *       |
     *       v
     *       B -> C -> A
     *       ^         |
     *       +---------+
     *
     *
     * We do not modify the linked-list nodes.
     * We only rotate HEAD/TAIL.
     *
     * Complexity:
     *
     *     O(1)
     *
     * --------------------------------------------------------
     */

    if (
        queue->heads[priority] !=
        queue->tails[priority]
    )
    {
        queue->heads[priority] =
            thread->runqueue_next;

        queue->tails[priority] =
            thread;
    }


    return thread;
}


/*
 * ============================================================
 * Count
 * ============================================================
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

uint64_t runqueue_count(
    const runqueue_t *queue
)
{
    if (queue == 0)
        return 0;


    return queue->count;
}


/*
 * ============================================================
 * Total count
 * ============================================================
 *
 * Compatibility function.
 *
 * Older kernel components use:
 *
 *     runqueue_total_count()
 *
 * The implementation is intentionally just an alias
 * to runqueue_count().
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

uint64_t runqueue_total_count(
    const runqueue_t *queue
)
{
    return runqueue_count(
        queue
    );
}


/*
 * ============================================================
 * Priority bitmap
 * ============================================================
 *
 * Complexity:
 *
 *     O(1)
 *
 * ============================================================
 */

uint64_t runqueue_priority_bitmap(
    const runqueue_t *queue
)
{
    if (queue == 0)
        return 0;


    return queue->priority_bitmap;
}


/*
 * ============================================================
 * Priority count
 * ============================================================
 *
 * Diagnostic function.
 *
 * This function walks one bucket and therefore is O(n).
 *
 * It must NEVER be used inside the scheduler hot path.
 *
 * ============================================================
 */

uint64_t runqueue_priority_count(
    const runqueue_t *queue,
    uint8_t priority
)
{
    if (
        queue == 0 ||
        !priority_valid(priority)
    )
    {
        return 0;
    }


    thread_t *head =
        queue->heads[priority];


    if (head == 0)
        return 0;


    uint64_t count =
        0;


    thread_t *current =
        head;


    do
    {
        count++;


        current =
            current->runqueue_next;

    }
    while (
        current != head
    );


    return count;
}


/*
 * ============================================================
 * Self-test helpers
 * ============================================================
 */

static void runqueue_test_thread_init(
    thread_t *thread,
    uint64_t tid,
    uint8_t priority
)
{
    __builtin_memset(
        thread,
        0,
        sizeof(thread_t)
    );


    thread->tid =
        tid;


    thread->state =
        THREAD_READY;


    thread->priority =
        priority;
}


/*
 * ============================================================
 * Self-test
 * ============================================================
 *
 * Tests:
 *
 *     1. Empty queue
 *     2. Initial bitmap
 *     3. Add
 *     4. Highest priority selection
 *     5. Multiple priority levels
 *     6. Round-robin
 *     7. Remove
 *     8. Count
 *     9. Duplicate insertion protection
 *    10. Bitmap cleanup
 *
 * ============================================================
 */

int runqueue_self_test(void)
{
    serial_write_string(
        "RUNQUEUE: self-test\n"
    );


    runqueue_t queue;


    runqueue_init(
        &queue
    );


    /*
     * --------------------------------------------------------
     * Test 1: empty queue
     * --------------------------------------------------------
     */

    if (
        runqueue_next(
            &queue
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: empty selection FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 2: initial state
     * --------------------------------------------------------
     */

    if (
        runqueue_count(
            &queue
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: initial count FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_total_count(
            &queue
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: total count FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_priority_bitmap(
            &queue
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: initial bitmap FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test threads
     * --------------------------------------------------------
     */

    thread_t thread_a;
    thread_t thread_b;
    thread_t thread_c;
    thread_t thread_d;


    /*
     * A = priority 4
     * B = priority 2
     * C = priority 4
     * D = priority 7
     *
     * Remember:
     *
     *     lower number = higher priority
     */

    runqueue_test_thread_init(
        &thread_a,
        1,
        4
    );


    runqueue_test_thread_init(
        &thread_b,
        2,
        2
    );


    runqueue_test_thread_init(
        &thread_c,
        3,
        4
    );


    runqueue_test_thread_init(
        &thread_d,
        4,
        7
    );


    /*
     * --------------------------------------------------------
     * Test 3: add A
     * --------------------------------------------------------
     */

    if (
        runqueue_add(
            &queue,
            &thread_a
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: add A FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_count(
            &queue
        ) != 1
    )
    {
        serial_write_string(
            "RUNQUEUE: count after A FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_priority_bitmap(
            &queue
        ) != (1ULL << 4)
    )
    {
        serial_write_string(
            "RUNQUEUE: bitmap after A FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 4: add B
     * --------------------------------------------------------
     */

    if (
        runqueue_add(
            &queue,
            &thread_b
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: add B FAILED\n"
        );

        return -1;
    }


    /*
     * Highest priority must be B.
     */

    if (
        runqueue_next(
            &queue
        ) != &thread_b
    )
    {
        serial_write_string(
            "RUNQUEUE: highest priority FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 5: add C and D
     * --------------------------------------------------------
     */

    if (
        runqueue_add(
            &queue,
            &thread_c
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: add C FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_add(
            &queue,
            &thread_d
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: add D FAILED\n"
        );

        return -1;
    }


    /*
     * Expected bitmap:
     *
     *     priority 2
     *     priority 4
     *     priority 7
     */

    uint64_t expected_bitmap =
        (1ULL << 2) |
        (1ULL << 4) |
        (1ULL << 7);


    if (
        runqueue_priority_bitmap(
            &queue
        ) != expected_bitmap
    )
    {
        serial_write_string(
            "RUNQUEUE: multi-priority bitmap FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 6: priority counts
     * --------------------------------------------------------
     */

    if (
        runqueue_priority_count(
            &queue,
            2
        ) != 1
    )
    {
        serial_write_string(
            "RUNQUEUE: priority 2 count FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_priority_count(
            &queue,
            4
        ) != 2
    )
    {
        serial_write_string(
            "RUNQUEUE: priority 4 count FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_priority_count(
            &queue,
            7
        ) != 1
    )
    {
        serial_write_string(
            "RUNQUEUE: priority 7 count FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 7: remove B
     * --------------------------------------------------------
     */

    if (
        runqueue_remove(
            &queue,
            &thread_b
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: remove B FAILED\n"
        );

        return -1;
    }


    /*
     * Priority 2 must disappear.
     */

    expected_bitmap =
        (1ULL << 4) |
        (1ULL << 7);


    if (
        runqueue_priority_bitmap(
            &queue
        ) != expected_bitmap
    )
    {
        serial_write_string(
            "RUNQUEUE: bitmap after B removal FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 8: priority 4 round-robin
     * --------------------------------------------------------
     *
     * Bucket:
     *
     *     A <-> C
     *
     * First:
     *
     *     A
     *
     * Then:
     *
     *     C
     *
     * Then:
     *
     *     A
     *
     * etc.
     */

    if (
        runqueue_next(
            &queue
        ) != &thread_a
    )
    {
        serial_write_string(
            "RUNQUEUE: RR first FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_next(
            &queue
        ) != &thread_c
    )
    {
        serial_write_string(
            "RUNQUEUE: RR second FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_next(
            &queue
        ) != &thread_a
    )
    {
        serial_write_string(
            "RUNQUEUE: RR third FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 9: count
     * --------------------------------------------------------
     */

    if (
        runqueue_count(
            &queue
        ) != 3
    )
    {
        serial_write_string(
            "RUNQUEUE: count FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_total_count(
            &queue
        ) != 3
    )
    {
        serial_write_string(
            "RUNQUEUE: total count FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Test 10: remove A
     * --------------------------------------------------------
     */

    if (
        runqueue_remove(
            &queue,
            &thread_a
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: remove A FAILED\n"
        );

        return -1;
    }


    /*
     * Priority 4 still contains C.
     */

    if (
        runqueue_priority_count(
            &queue,
            4
        ) != 1
    )
    {
        serial_write_string(
            "RUNQUEUE: priority 4 after removal FAILED\n"
        );

        return -1;
    }


    /*
     * C must be selected before D.
     */

    if (
        runqueue_next(
            &queue
        ) != &thread_c
    )
    {
        serial_write_string(
            "RUNQUEUE: remaining priority 4 FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Remove C
     * --------------------------------------------------------
     */

    if (
        runqueue_remove(
            &queue,
            &thread_c
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: remove C FAILED\n"
        );

        return -1;
    }


    /*
     * Only D remains.
     */

    if (
        runqueue_next(
            &queue
        ) != &thread_d
    )
    {
        serial_write_string(
            "RUNQUEUE: priority 7 FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Remove D
     * --------------------------------------------------------
     */

    if (
        runqueue_remove(
            &queue,
            &thread_d
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: remove D FAILED\n"
        );

        return -1;
    }


    /*
     * Queue must now be completely empty.
     */

    if (
        runqueue_count(
            &queue
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: final count FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_priority_bitmap(
            &queue
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: final bitmap FAILED\n"
        );

        return -1;
    }


    if (
        runqueue_next(
            &queue
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: final selection FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Duplicate insertion protection
     * --------------------------------------------------------
     */

    thread_a.state =
        THREAD_READY;

    thread_a.priority =
        0;

    thread_a.runqueue_next =
        0;

    thread_a.runqueue_prev =
        0;

    thread_a.runqueue_linked =
        0;


    /*
     * First insertion must work.
     */

    if (
        runqueue_add(
            &queue,
            &thread_a
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: re-add FAILED\n"
        );

        return -1;
    }


    /*
     * Second insertion must fail.
     */

    if (
        runqueue_add(
            &queue,
            &thread_a
        ) == 0
    )
    {
        serial_write_string(
            "RUNQUEUE: duplicate insertion FAILED\n"
        );

        return -1;
    }


    /*
     * Cleanup.
     */

    if (
        runqueue_remove(
            &queue,
            &thread_a
        ) != 0
    )
    {
        serial_write_string(
            "RUNQUEUE: final cleanup FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Runqueue stress test (capacity, wrap-around, integrity)
     * Guarded behind BITEOS_SELFTEST=1 so production init
     * retains essential lightweight checks without running
     * expensive diagnostic stress suites.
     * --------------------------------------------------------
     */

#if BITEOS_SELFTEST
    if (runqueue_stress_self_test() != 0)
    {
        serial_write_string(
            "RUNQUEUE: stress self-test FAILED\n"
        );

        return -1;
    }
#endif


    /*
     * --------------------------------------------------------
     * Success
     * --------------------------------------------------------
     */

    serial_write_string(
        "RUNQUEUE: self-test OK\n"
    );


    return 0;
}


/*
 * ============================================================
 * Runqueue stress self-test
 * ============================================================
 *
 * Validates:
 *   1. Full 64-priority bucket capacity saturation and bitmap tracking
 *   2. Duplicate insertion rejection across all levels
 *   3. Strict highest-priority selection ordering
 *   4. Multi-thread circular wrap-around rotation (512 iterations)
 *   5. Bidirectional pointer invariants across circular rotations
 *   6. Arbitrary-order removal churn (head, tail, middle, singleton)
 *   7. Zero-leak complete drainage of count and priority bitmap
 * ============================================================
 */

#if BITEOS_SELFTEST
int runqueue_stress_self_test(void)
{
    serial_write_string(
        "[RUNQUEUE-STRESS] Starting runqueue capacity & wrap stress test\n"
    );

    static runqueue_t queue;
    runqueue_init(&queue);

    static thread_t stress_pool[64];

    /*
     * --------------------------------------------------------
     * Phase 1: All 64 priority levels saturation & bitmap tracking
     *
     * BiteOS runqueue maintains 64 discrete priority buckets tracked
     * by a 64-bit bitmap. We saturate all 64 levels with distinct
     * threads to test complete bitmap and multi-level drain.
     * --------------------------------------------------------
     */

    for (uint64_t i = 0; i < 64; i++)
    {
        runqueue_test_thread_init(
            &stress_pool[i],
            100ULL + i,
            (uint8_t)i
        );

        if (runqueue_add(&queue, &stress_pool[i]) != 0)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 1 add FAILED at index\n"
            );
            return -1;
        }

        if (runqueue_count(&queue) != (i + 1))
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 1 count mismatch FAILED\n"
            );
            return -1;
        }

        if (stress_pool[i].runqueue_linked != 1)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 1 linked flag FAILED\n"
            );
            return -1;
        }

        /* Duplicate insertion must be rejected */
        if (runqueue_add(&queue, &stress_pool[i]) == 0)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 1 duplicate accepted FAILED\n"
            );
            return -1;
        }
    }

    if (runqueue_priority_bitmap(&queue) != 0xFFFFFFFFFFFFFFFFULL)
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 1 full bitmap FAILED\n"
        );
        return -1;
    }

    serial_write_string(
        "[RUNQUEUE-STRESS] 64 priority levels saturation -> OK\n"
    );

    /*
     * --------------------------------------------------------
     * Phase 2: Priority preemption & step-down drain
     * --------------------------------------------------------
     */

    for (uint64_t p = 0; p < 64; p++)
    {
        thread_t *selected = runqueue_next(&queue);

        if (selected != &stress_pool[p])
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 2 priority order FAILED\n"
            );
            return -1;
        }

        if (runqueue_remove(&queue, selected) != 0)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 2 remove FAILED\n"
            );
            return -1;
        }

        if (selected->runqueue_linked != 0 ||
            selected->runqueue_next != 0 ||
            selected->runqueue_prev != 0)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 2 unlink integrity FAILED\n"
            );
            return -1;
        }

        /* Bit p must now be cleared */
        if ((runqueue_priority_bitmap(&queue) & (1ULL << p)) != 0)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 2 bitmap clear FAILED\n"
            );
            return -1;
        }

        if (runqueue_count(&queue) != (63 - p))
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 2 decrement count FAILED\n"
            );
            return -1;
        }
    }

    if (runqueue_count(&queue) != 0 ||
        runqueue_priority_bitmap(&queue) != 0 ||
        runqueue_next(&queue) != 0)
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 2 empty queue state FAILED\n"
        );
        return -1;
    }

    serial_write_string(
        "[RUNQUEUE-STRESS] 64 priority levels step-down drain -> OK\n"
    );

    /*
     * --------------------------------------------------------
     * Phase 3: Single-bucket 16-thread wrap-around rotation
     * --------------------------------------------------------
     */

    const uint64_t k_bucket_threads = 16;

    for (uint64_t i = 0; i < k_bucket_threads; i++)
    {
        runqueue_test_thread_init(
            &stress_pool[i],
            200ULL + i,
            0
        );

        if (runqueue_add(&queue, &stress_pool[i]) != 0)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 3 bucket populate FAILED\n"
            );
            return -1;
        }
    }

    /* Verify 512 continuous circular rotations */
    for (uint64_t rot = 0; rot < 512; rot++)
    {
        uint64_t expected_idx = rot % k_bucket_threads;

        thread_t *selected = runqueue_next(&queue);

        if (selected != &stress_pool[expected_idx])
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 3 wrap-around rotation FAILED\n"
            );
            return -1;
        }

        /* Circular invariant check */
        if (queue.heads[0]->runqueue_prev != queue.tails[0] ||
            queue.tails[0]->runqueue_next != queue.heads[0])
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 3 head/tail circular link FAILED\n"
            );
            return -1;
        }

        /* Bidirectional invariant check for all threads in the ring */
        for (uint64_t t = 0; t < k_bucket_threads; t++)
        {
            thread_t *curr = &stress_pool[t];

            if (curr->runqueue_next->runqueue_prev != curr ||
                curr->runqueue_prev->runqueue_next != curr)
            {
                serial_write_string(
                    "[RUNQUEUE-STRESS] Phase 3 bidirectional link FAILED\n"
                );
                return -1;
            }
        }
    }

    serial_write_string(
        "[RUNQUEUE-STRESS] 512 single-bucket wrap-around rotations -> OK\n"
    );

    /*
     * --------------------------------------------------------
     * Phase 4: Arbitrary-order removal churn & integrity
     * --------------------------------------------------------
     *
     * Remove from head, middle, and tail sequentially.
     */

    /* Remove head */
    thread_t *rem_head = queue.heads[0];
    if (runqueue_remove(&queue, rem_head) != 0 ||
        rem_head->runqueue_linked != 0)
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 4 remove head FAILED\n"
        );
        return -1;
    }

    /* Remove tail */
    thread_t *rem_tail = queue.tails[0];
    if (runqueue_remove(&queue, rem_tail) != 0 ||
        rem_tail->runqueue_linked != 0)
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 4 remove tail FAILED\n"
        );
        return -1;
    }

    /* Remove middle */
    thread_t *rem_mid = queue.heads[0]->runqueue_next;
    if (runqueue_remove(&queue, rem_mid) != 0 ||
        rem_mid->runqueue_linked != 0)
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 4 remove middle FAILED\n"
        );
        return -1;
    }

    /* Verify list still circular with remaining 13 threads */
    if (runqueue_count(&queue) != 13 ||
        queue.heads[0]->runqueue_prev != queue.tails[0] ||
        queue.tails[0]->runqueue_next != queue.heads[0])
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 4 intermediate churn invariant FAILED\n"
        );
        return -1;
    }

    /* Drain down to 1 element */
    while (runqueue_count(&queue) > 1)
    {
        thread_t *target = queue.heads[0];
        if (runqueue_remove(&queue, target) != 0)
        {
            serial_write_string(
                "[RUNQUEUE-STRESS] Phase 4 drain removal FAILED\n"
            );
            return -1;
        }
    }

    /* Singleton element check */
    if (queue.heads[0] != queue.tails[0] ||
        queue.heads[0]->runqueue_next != queue.heads[0] ||
        queue.heads[0]->runqueue_prev != queue.heads[0])
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 4 singleton invariant FAILED\n"
        );
        return -1;
    }

    /* Remove final element */
    if (runqueue_remove(&queue, queue.heads[0]) != 0 ||
        runqueue_count(&queue) != 0 ||
        queue.priority_bitmap != 0 ||
        queue.heads[0] != 0 ||
        queue.tails[0] != 0)
    {
        serial_write_string(
            "[RUNQUEUE-STRESS] Phase 4 final element removal FAILED\n"
        );
        return -1;
    }

    serial_write_string(
        "[RUNQUEUE-STRESS] Arbitrary removal churn & singleton invariant -> OK\n"
    );
    serial_write_string(
        "[RUNQUEUE-STRESS] All runqueue stress checks passed -> OK\n"
    );

    return 0;
}
#else
int runqueue_stress_self_test(void)
{
    return 0;
}
#endif
