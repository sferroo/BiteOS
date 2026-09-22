#include <stdint.h>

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
     * Success
     * --------------------------------------------------------
     */

    serial_write_string(
        "RUNQUEUE: self-test OK\n"
    );


    return 0;
}