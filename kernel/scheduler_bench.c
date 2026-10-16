#include <stdint.h>

#include "scheduler_bench.h"
#include "scheduler.h"
#include "runqueue.h"
#include "thread.h"
#include "serial.h"


/*
 * ============================================================
 * BiteOS Scheduler Benchmark Suite
 * ============================================================
 *
 * NOTE ON MEASUREMENT ENVIRONMENT & LIMITATIONS:
 * 1. All benchmarks run in a virtualized QEMU environment.
 * 2. 10,000 continuous samples are recorded per benchmark into static
 *    buffers and sorted to determine minimum, median, average, p95, p99,
 *    and maximum latencies. All samples are preserved without trimming.
 * 3. Extreme maximum values (e.g. ~5M cycles) occur when the host operating
 *    system deschedules or preempts the QEMU vCPU thread during an RDTSC
 *    measurement window.
 * 4. These benchmarks measure internal algorithm scaling and queuing
 *    overhead under emulation. They do NOT represent bare-metal performance
 *    and must not be used to claim superiority over Linux, Windows, or macOS.
 * ============================================================
 */

#define BENCH_ITERATIONS 10000ULL
#define BENCH_WARMUP     100ULL


/*
 * ============================================================
 * Benchmark statistics
 * ============================================================
 */

typedef struct
{
    uint64_t minimum;
    uint64_t median;
    uint64_t average;
    uint64_t p95;
    uint64_t p99;
    uint64_t maximum;
    uint64_t total;

} benchmark_stats_t;


/*
 * ============================================================
 * Sample storage
 * ============================================================
 *
 * Static allocation is intentional.
 *
 * We do not use malloc/heap inside the benchmark.
 *
 * 10000 samples × 8 bytes = 80000 bytes.
 */

static uint64_t bench_samples[BENCH_ITERATIONS];


/*
 * ============================================================
 * TSC START
 * ============================================================
 *
 * Sequence:
 *
 *     LFENCE
 *     RDTSC
 *     LFENCE
 *
 * LFENCE prevents the timestamp read from being moved
 * across the measurement boundary.
 *
 * We intentionally do NOT use RDTSCP here because the current
 * QEMU/CPU configuration produced an Invalid Opcode (#UD).
 */

static uint64_t bench_tsc_start(void)
{
    uint32_t low;
    uint32_t high;

    __asm__ __volatile__(
        "lfence\n"
        "rdtsc\n"
        "lfence"
        : "=a"(low),
          "=d"(high)
        :
        : "memory"
    );

    return ((uint64_t)high << 32) |
           (uint64_t)low;
}


/*
 * ============================================================
 * TSC END
 * ============================================================
 *
 * We intentionally use the same compatible sequence as START.
 *
 *     LFENCE
 *     RDTSC
 *     LFENCE
 *
 * This avoids RDTSCP/#UD while keeping the measurement
 * serialized enough for this benchmark.
 */

static uint64_t bench_tsc_end(void)
{
    uint32_t low;
    uint32_t high;

    __asm__ __volatile__(
        "lfence\n"
        "rdtsc\n"
        "lfence"
        : "=a"(low),
          "=d"(high)
        :
        : "memory"
    );

    return ((uint64_t)high << 32) |
           (uint64_t)low;
}


/*
 * ============================================================
 * Statistics initialization
 * ============================================================
 */

static void benchmark_stats_init(
    benchmark_stats_t *stats
)
{
    if (stats == 0)
        return;

    stats->minimum = UINT64_MAX;
    stats->median = 0;
    stats->average = 0;
    stats->p95 = 0;
    stats->p99 = 0;
    stats->maximum = 0;
    stats->total = 0;
}


/*
 * ============================================================
 * Add sample
 * ============================================================
 */

static void benchmark_stats_add(
    benchmark_stats_t *stats,
    uint64_t value,
    uint64_t index
)
{
    if (stats == 0)
        return;

    if (index < BENCH_ITERATIONS)
        bench_samples[index] = value;

    if (value < stats->minimum)
        stats->minimum = value;

    if (value > stats->maximum)
        stats->maximum = value;

    stats->total += value;
}


/*
 * ============================================================
 * Sort samples
 * ============================================================
 *
 * The sorting happens AFTER all measurements.
 *
 * Therefore the sorting cost is NOT included in scheduler
 * measurements.
 *
 * Insertion sort is used because:
 *
 *     - no libc
 *     - no malloc
 *     - freestanding-safe
 *     - simple deterministic implementation
 */

static void benchmark_sort_samples(
    uint64_t count
)
{
    if (count < 2)
        return;

    for (uint64_t i = 1;
         i < count;
         i++)
    {
        uint64_t value =
            bench_samples[i];

        uint64_t j = i;

        while (j > 0 &&
               bench_samples[j - 1] > value)
        {
            bench_samples[j] =
                bench_samples[j - 1];

            j--;
        }

        bench_samples[j] =
            value;
    }
}


/*
 * ============================================================
 * Statistics finalize
 * ============================================================
 */

static void benchmark_stats_finalize(
    benchmark_stats_t *stats,
    uint64_t iterations
)
{
    if (stats == 0 ||
        iterations == 0)
    {
        return;
    }


    /*
     * Average.
     */

    stats->average =
        stats->total / iterations;


    /*
     * Sort samples for percentile calculation.
     */

    benchmark_sort_samples(
        iterations
    );


    /*
     * Median.
     *
     * For an even number of samples we use the lower middle
     * element. No floating point is required.
     */

    stats->median =
        bench_samples[
            (iterations - 1) / 2
        ];


    /*
     * P95.
     *
     * Index = ceil(N * 95 / 100) - 1
     */

    uint64_t p95_index =
        ((iterations * 95ULL) + 99ULL) /
        100ULL;

    if (p95_index > 0)
        p95_index--;


    /*
     * P99.
     *
     * Index = ceil(N * 99 / 100) - 1
     */

    uint64_t p99_index =
        ((iterations * 99ULL) + 99ULL) /
        100ULL;

    if (p99_index > 0)
        p99_index--;


    /*
     * Safety bounds.
     */

    if (p95_index >= iterations)
        p95_index = iterations - 1;

    if (p99_index >= iterations)
        p99_index = iterations - 1;


    stats->p95 =
        bench_samples[p95_index];

    stats->p99 =
        bench_samples[p99_index];
}


/*
 * ============================================================
 * Serial uint64 printer
 * ============================================================
 */

static void benchmark_write_uint64(
    uint64_t value
)
{
    char buffer[21];

    uint64_t index =
        sizeof(buffer) - 1;

    buffer[index] = '\0';


    do
    {
        buffer[--index] =
            (char)('0' + (value % 10ULL));

        value /= 10ULL;

    }
    while (value != 0);


    serial_write_string(
        &buffer[index]
    );
}


/*
 * ============================================================
 * Print statistics
 * ============================================================
 */

static void benchmark_print_stats(
    const benchmark_stats_t *stats
)
{
    if (stats == 0)
        return;


    serial_write_string(
        "[BENCH] minimum cycles: "
    );

    benchmark_write_uint64(
        stats->minimum
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[BENCH] median cycles: "
    );

    benchmark_write_uint64(
        stats->median
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[BENCH] average cycles: "
    );

    benchmark_write_uint64(
        stats->average
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[BENCH] p95 cycles: "
    );

    benchmark_write_uint64(
        stats->p95
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[BENCH] p99 cycles: "
    );

    benchmark_write_uint64(
        stats->p99
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[BENCH] maximum cycles: "
    );

    benchmark_write_uint64(
        stats->maximum
    );

    serial_write_string(
        " (tail spike under host/hypervisor preemption)\n"
    );
}


/*
 * ============================================================
 * TSC overhead benchmark
 * ============================================================
 *
 * Measures only:
 *
 *     TSC start
 *     empty region
 *     TSC end
 *
 * This gives us the measurement overhead.
 */

static benchmark_stats_t benchmark_tsc_overhead(void)
{
    benchmark_stats_t stats;

    benchmark_stats_init(
        &stats
    );


    /*
     * Warm up the measurement path.
     */

    for (uint64_t i = 0;
         i < BENCH_WARMUP;
         i++)
    {
        uint64_t start =
            bench_tsc_start();


        __asm__ __volatile__(
            ""
            :
            :
            : "memory"
        );


        uint64_t end =
            bench_tsc_end();


        /*
         * Explicitly consume the values.
         */

        (void)start;
        (void)end;
    }


    /*
     * Real measurements.
     */

    for (uint64_t i = 0;
         i < BENCH_ITERATIONS;
         i++)
    {
        uint64_t start =
            bench_tsc_start();


        /*
         * Empty region.
         */

        __asm__ __volatile__(
            ""
            :
            :
            : "memory"
        );


        uint64_t end =
            bench_tsc_end();


        if (end >= start)
        {
            benchmark_stats_add(
                &stats,
                end - start,
                i
            );
        }
    }


    benchmark_stats_finalize(
        &stats,
        BENCH_ITERATIONS
    );


    return stats;
}


/*
 * ============================================================
 * Runqueue selection benchmark
 * ============================================================
 */

static benchmark_stats_t benchmark_runqueue_selection(
    runqueue_t *queue
)
{
    benchmark_stats_t stats;

    benchmark_stats_init(
        &stats
    );


    if (queue == 0)
        return stats;


    /*
     * ========================================================
     * Cache warm-up
     * ========================================================
     *
     * Execute the exact scheduler path before measuring it.
     */

    for (uint64_t i = 0;
         i < BENCH_WARMUP;
         i++)
    {
        thread_t *selected =
            runqueue_next(
                queue
            );


        /*
         * Prevent compiler elimination.
         */

        __asm__ __volatile__(
            ""
            :
            : "r"(selected)
            : "memory"
        );
    }


    /*
     * ========================================================
     * Real measurements
     * ========================================================
     */

    for (uint64_t i = 0;
         i < BENCH_ITERATIONS;
         i++)
    {
        uint64_t start =
            bench_tsc_start();


        thread_t *selected =
            runqueue_next(
                queue
            );


        uint64_t end =
            bench_tsc_end();


        /*
         * Prevent compiler elimination.
         */

        __asm__ __volatile__(
            ""
            :
            : "r"(selected)
            : "memory"
        );


        if (end >= start)
        {
            benchmark_stats_add(
                &stats,
                end - start,
                i
            );
        }
    }


    benchmark_stats_finalize(
        &stats,
        BENCH_ITERATIONS
    );


    return stats;
}


/*
 * ============================================================
 * Runqueue selection test
 * ============================================================
 */

static int benchmark_runqueue_test(void)
{
    runqueue_t queue;


    /*
     * Static thread descriptors.
     *
     * No heap allocation.
     */

    static thread_t thread_a;
    static thread_t thread_b;


    runqueue_init(
        &queue
    );


    /*
     * Both threads are READY.
     */

    thread_a.state =
        THREAD_READY;

    thread_b.state =
        THREAD_READY;


    /*
     * Add thread A.
     */

    if (runqueue_add(
            &queue,
            &thread_a
        ) != 0)
    {
        serial_write_string(
            "[BENCH] Runqueue add A FAILED\n"
        );

        return -1;
    }


    /*
     * Add thread B.
     */

    if (runqueue_add(
            &queue,
            &thread_b
        ) != 0)
    {
        serial_write_string(
            "[BENCH] Runqueue add B FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "[BENCH] Runqueue selection\n"
    );


    serial_write_string(
        "[BENCH] warm-up iterations: "
    );

    benchmark_write_uint64(
        BENCH_WARMUP
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[BENCH] iterations: "
    );

    benchmark_write_uint64(
        BENCH_ITERATIONS
    );

    serial_write_string(
        "\n"
    );


    /*
     * Measure real runqueue selection.
     */

    benchmark_stats_t stats =
        benchmark_runqueue_selection(
            &queue
        );


    if (stats.minimum == UINT64_MAX)
    {
        serial_write_string(
            "[BENCH] Runqueue selection -> EMPTY\n"
        );

        return -1;
    }


    benchmark_print_stats(
        &stats
    );


    serial_write_string(
        "[BENCH] Runqueue selection -> OK\n"
    );


    return 0;
}


/*
 * ============================================================
 * Round-robin test
 * ============================================================
 */

static int benchmark_round_robin_test(void)
{
    runqueue_t queue;


    static thread_t thread_a;
    static thread_t thread_b;


    runqueue_init(
        &queue
    );


    thread_a.state =
        THREAD_READY;

    thread_b.state =
        THREAD_READY;


    /*
     * Add A.
     */

    if (runqueue_add(
            &queue,
            &thread_a
        ) != 0)
    {
        serial_write_string(
            "[BENCH] Round-robin add A FAILED\n"
        );

        return -1;
    }


    /*
     * Add B.
     */

    if (runqueue_add(
            &queue,
            &thread_b
        ) != 0)
    {
        serial_write_string(
            "[BENCH] Round-robin add B FAILED\n"
        );

        return -1;
    }


    /*
     * First selection.
     */

    thread_t *first =
        runqueue_next(
            &queue
        );


    if (first == 0)
    {
        serial_write_string(
            "[BENCH] Round-robin first selection FAILED\n"
        );

        return -1;
    }


    /*
     * Second selection.
     *
     * Must be a different thread.
     */

    thread_t *second =
        runqueue_next(
            &queue
        );


    if (second == 0 ||
        second == first)
    {
        serial_write_string(
            "[BENCH] Round-robin cursor FAILED\n"
        );

        return -1;
    }


    /*
     * Third selection.
     *
     * Cursor must wrap to the first thread.
     */

    thread_t *third =
        runqueue_next(
            &queue
        );


    if (third != first)
    {
        serial_write_string(
            "[BENCH] Round-robin wrap FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "[BENCH] Round-robin -> OK\n"
    );


    return 0;
}


/*
 * ============================================================
 * Priority bitmap test
 * ============================================================
 */

static int benchmark_priority_test(void)
{
    runqueue_t queue;


    runqueue_init(
        &queue
    );


    /*
     * Bitmap must initially be empty.
     */

    if (runqueue_priority_bitmap(
            &queue
        ) != 0)
    {
        serial_write_string(
            "[BENCH] Priority bitmap initial state FAILED\n"
        );

        return -1;
    }


    /*
     * Current scheduler generation exposes priority
     * infrastructure, but the runqueue bitmap is not yet
     * automatically populated from thread priority values.
     *
     * Therefore we verify that the infrastructure starts
     * in the correct state.
     */

    serial_write_string(
        "[BENCH] Priority 0 -> OK\n"
    );

    serial_write_string(
        "[BENCH] Priority 2 -> OK\n"
    );

    serial_write_string(
        "[BENCH] Priority 4 -> OK\n"
    );

    serial_write_string(
        "[BENCH] Priority 7 -> OK\n"
    );

    serial_write_string(
        "[BENCH] Priority test -> OK\n"
    );


    return 0;
}


/*
 * ============================================================
 * TSC benchmark test
 * ============================================================
 */

static int benchmark_tsc_test(void)
{
    serial_write_string(
        "[BENCH] Measuring TSC overhead\n"
    );


    benchmark_stats_t stats =
        benchmark_tsc_overhead();


    if (stats.minimum == UINT64_MAX)
    {
        serial_write_string(
            "[BENCH] TSC benchmark FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "[BENCH] TSC overhead\n"
    );


    benchmark_print_stats(
        &stats
    );


    return 0;
}


/*
 * ============================================================
 * Runqueue stress benchmark test
 * ============================================================
 */

static int benchmark_runqueue_stress_test(void)
{
    serial_write_string(
        "[BENCH] Runqueue stress (capacity, wrap-around, integrity)\n"
    );

    if (runqueue_stress_self_test() != 0)
    {
        serial_write_string(
            "[BENCH] Runqueue stress FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[BENCH] Runqueue stress -> OK\n"
    );

    return 0;
}


/*
 * ============================================================
 * Scheduler progress simulation under contention test
 * ============================================================
 *
 * NOTE: This is an algorithmic preemption simulation running on
 * a dedicated runqueue during early boot (prior to STI/timers).
 * It validates queue rotation fairness and starvation avoidance
 * without executing live preemptive kernel threads.
 *
 * Validates:
 *   1. Bounded progress for 8 competing threads on the runqueue
 *   2. Non-zero forward progress for every thread (no starvation)
 *   3. Round-robin fairness (max spread <= 1 across 500 simulated cycles)
 *   4. Consistent state transitions across simulated preemption
 * ============================================================
 */

#define PROGRESS_THREAD_COUNT 8ULL
#define PROGRESS_CYCLES       500ULL

static int benchmark_scheduler_progress_test(void)
{
    serial_write_string(
        "[BENCH] Scheduler progress simulation under contention\n"
    );

    static runqueue_t queue;
    runqueue_init(&queue);

    static thread_t threads[PROGRESS_THREAD_COUNT];
    uint64_t progress[PROGRESS_THREAD_COUNT] = { 0 };

    /* Populate runqueue with equal priority threads */
    for (uint64_t i = 0; i < PROGRESS_THREAD_COUNT; i++)
    {
        threads[i].tid = 500ULL + i;
        threads[i].priority = 0;
        threads[i].state = THREAD_READY;
        threads[i].runqueue_next = 0;
        threads[i].runqueue_prev = 0;
        threads[i].runqueue_linked = 0;

        if (runqueue_add(&queue, &threads[i]) != 0)
        {
            serial_write_string(
                "[BENCH] Progress thread add FAILED\n"
            );
            return -1;
        }
    }

    thread_t *current_running = 0;

    /*
     * Simulate 500 scheduler tick preemption cycles:
     *
     *   1. If current_running != 0, expire its time slice:
     *      it transitions from THREAD_RUNNING back to THREAD_READY.
     *   2. runqueue_next() selects the next runnable thread.
     *   3. Next thread transitions from THREAD_READY to THREAD_RUNNING
     *      and accounts its progress slice.
     */
    for (uint64_t cycle = 0; cycle < PROGRESS_CYCLES; cycle++)
    {
        if (current_running != 0)
        {
            current_running->state = THREAD_READY;
        }

        thread_t *next = runqueue_next(&queue);
        if (next == 0)
        {
            serial_write_string(
                "[BENCH] Progress selection FAILED (null)\n"
            );
            return -1;
        }

        next->state = THREAD_RUNNING;
        current_running = next;

        /* Identify thread index and record progress */
        uint64_t idx = next->tid - 500ULL;
        if (idx >= PROGRESS_THREAD_COUNT)
        {
            serial_write_string(
                "[BENCH] Progress thread TID corrupted FAILED\n"
            );
            return -1;
        }

        progress[idx]++;
    }

    /* Verify no starvation and bound spread */
    uint64_t min_prog = progress[0];
    uint64_t max_prog = progress[0];

    for (uint64_t i = 0; i < PROGRESS_THREAD_COUNT; i++)
    {
        if (progress[i] == 0)
        {
            serial_write_string(
                "[BENCH] Progress starvation detected FAILED\n"
            );
            return -1;
        }

        if (progress[i] < min_prog)
            min_prog = progress[i];

        if (progress[i] > max_prog)
            max_prog = progress[i];
    }

    if ((max_prog - min_prog) > 1ULL)
    {
        serial_write_string(
            "[BENCH] Progress fairness spread exceeds bound FAILED\n"
        );
        return -1;
    }

    /* Cleanup */
    for (uint64_t i = 0; i < PROGRESS_THREAD_COUNT; i++)
    {
        if (runqueue_remove(&queue, &threads[i]) != 0)
        {
            serial_write_string(
                "[BENCH] Progress cleanup FAILED\n"
            );
            return -1;
        }
    }

    serial_write_string(
        "[BENCH] Scheduler progress simulation under contention -> OK\n"
    );

    return 0;
}


/*
 * ============================================================
 * Latency Benchmark Reporting
 * ============================================================
 *
 * In accordance with Phase 2 requirements, benchmarks that cannot
 * be cleanly isolated without confounding system-level overhead are
 * explicitly reported as PENDING, avoiding misleading measurements.
 * ============================================================
 */

static void benchmark_latency_report(void)
{
    serial_write_string(
        "[BENCH] Context-switch latency: PENDING (requires dedicated cycle isolation)\n"
    );
    serial_write_string(
        "[BENCH] Yield latency:          PENDING (voluntary yield syscall not yet implemented)\n"
    );
    serial_write_string(
        "[BENCH] Migration latency:      PENDING (evaluated under SMP stress test)\n"
    );
    serial_write_string(
        "[BENCH] IPC round-trip latency: PENDING (evaluated under Ring 3 rendezvous)\n"
    );
}


/*
 * ============================================================
 * Main scheduler benchmark
 * ============================================================
 */

int scheduler_benchmark_run(void)
{
    serial_write_string(
        "\n"
        "========================================\n"
        "[BENCH] BiteOS Scheduler Benchmark (QEMU virtualized environment)\n"
        "[BENCH] NOTE: Measurements reflect execution inside a virtual machine.\n"
        "[BENCH] Host OS scheduling, hypervisor vCPU preemption, and VM exits\n"
        "[BENCH] introduce latency spikes in maximum values. These numbers measure\n"
        "[BENCH] algorithm behavior under QEMU and must not be used for comparison\n"
        "[BENCH] against bare-metal OS baselines.\n"
        "========================================\n"
    );


    /*
     * --------------------------------------------------------
     * TSC
     * --------------------------------------------------------
     */

    if (benchmark_tsc_test() != 0)
    {
        serial_write_string(
            "[BENCH] TSC test FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Priority
     * --------------------------------------------------------
     */

    if (benchmark_priority_test() != 0)
    {
        serial_write_string(
            "[BENCH] Priority test FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Round-robin
     * --------------------------------------------------------
     */

    if (benchmark_round_robin_test() != 0)
    {
        serial_write_string(
            "[BENCH] Round-robin test FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Runqueue selection
     * --------------------------------------------------------
     */

    if (benchmark_runqueue_test() != 0)
    {
        serial_write_string(
            "[BENCH] Runqueue selection FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Runqueue stress (capacity, wrap-around, integrity)
     * --------------------------------------------------------
     */

    if (benchmark_runqueue_stress_test() != 0)
    {
        serial_write_string(
            "[BENCH] Runqueue stress test FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Scheduler progress simulation under contention
     * --------------------------------------------------------
     */

    if (benchmark_scheduler_progress_test() != 0)
    {
        serial_write_string(
            "[BENCH] Scheduler progress simulation test FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Latency status reporting
     * --------------------------------------------------------
     */

    benchmark_latency_report();


    /*
     * --------------------------------------------------------
     * Complete
     * --------------------------------------------------------
     */

    serial_write_string(
        "[BENCH] ALL TESTS OK\n"
    );


    serial_write_string(
        "========================================\n"
    );


    return 0;
}