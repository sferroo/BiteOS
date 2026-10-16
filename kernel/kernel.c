#include <stdint.h>

#include "vga.h"

#include "serial.h"

#include "gdt.h"

#include "idt.h"

#include "pic.h"

#include "pmm.h"

#include "vmm.h"

#include "heap.h"

#include "timer.h"

#include "keyboard.h"

#include "multiboot.h"

#include "tss.h"

#include "address_space.h"

#include "process.h"

#include "thread.h"

#include "kstack.h"

#include "context.h"

#include "scheduler.h"

#include "scheduler_bench.h"

#include "cpu.h"

#include "atomic.h"

#include "spinlock.h"

#include "cpuid.h"

#include "acpi.h"

#include "apic.h"

#include "smp.h"
#include "smp_concurrent_test.h"
#include "biteos_config.h"
#include "tlbseed.h"

#if !BITEOS_SELFTEST
/* Optional suite call sites are compiled out; keep objects without unused-function noise. */
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#endif


#include "user_space.h"
#include "ipc.h"


/*

 * ============================================================

 * Scheduler test counters

 * ============================================================

 */

static volatile uint64_t scheduler_test_a_count;

static volatile uint64_t scheduler_test_b_count;

/*
 * ============================================================
 * Real preemptive Round-Robin test
 * ============================================================
 */

#define SCHED_RR_THREAD_COUNT 4
#define SCHED_RR_TEST_TICKS   100

static volatile uint64_t scheduler_rr_count[SCHED_RR_THREAD_COUNT];
static volatile uint8_t scheduler_rr_started;
static volatile uint8_t scheduler_rr_done_logged;
static volatile uint8_t scheduler_rr_finished;
static volatile uint64_t scheduler_rr_end_tick;
static thread_t *scheduler_rr_threads[SCHED_RR_THREAD_COUNT];

/*

 * ============================================================

 * Forward declarations

 * ============================================================

 */

static void biteos_dashboard_init(void);

void biteos_dashboard_update(void);

static void scheduler_test_a(void);

static void scheduler_test_b(void);

static void scheduler_rr_c(void);

static void scheduler_rr_d(void);

static void scheduler_rr_e(void);

static void scheduler_rr_f(void);

static void scheduler_rr_run(uint32_t index);

static int scheduler_rr_activate(void);

static int scheduler_affinity_self_test(void);
static int scheduler_migration_self_test(void);
static int scheduler_migration_stress_self_test(void);
static int scheduler_multi_queue_smp_stress_self_test(void);


/*
 * ============================================================
 * Integrated SMP scheduler stress test
 * ============================================================
 *
 * This test intentionally runs on top of the already validated
 * scheduler primitives. It does not replace or bypass them.
 *
 * Four workers are pinned one-per-CPU and continuously execute.
 * A controller on CPU0 periodically wakes blocked workers and
 * repeatedly migrates a READY control thread through:
 *
 *     CPU0 -> CPU1 -> CPU2 -> CPU3 -> CPU0
 *
 * The test therefore exercises preemption, blocking/wake,
 * cross-CPU wake, affinity and migration while all CPUs are
 * simultaneously executing scheduler workload.
 */

#define SCHED_INTEGRATED_CPU_COUNT       4
#define SCHED_INTEGRATED_TEST_TICKS      1800
#define SCHED_INTEGRATED_WORKER_COUNT    4
#define SCHED_INTEGRATED_BLOCK_PERIOD    0x40000ULL

static volatile uint64_t scheduler_integrated_worker_count[SCHED_INTEGRATED_WORKER_COUNT];
static volatile uint64_t scheduler_integrated_wake_count;
static volatile uint64_t scheduler_integrated_migration_count;
static volatile uint64_t scheduler_integrated_migration_attempts;
static volatile uint64_t scheduler_integrated_invariant_failures;
volatile uint8_t scheduler_integrated_started;
static volatile uint8_t scheduler_integrated_finished;
static volatile uint64_t scheduler_integrated_end_tick;

static thread_t *scheduler_integrated_workers[SCHED_INTEGRATED_WORKER_COUNT];
static thread_t *scheduler_integrated_controller;
static thread_t *scheduler_integrated_migration_target;

static void scheduler_integrated_worker_run(uint32_t index);
static void scheduler_integrated_worker0(void);
static void scheduler_integrated_worker1(void);
static void scheduler_integrated_worker2(void);
static void scheduler_integrated_worker3(void);
static void scheduler_integrated_migration_target_run(void);
static void scheduler_integrated_controller_run(void);
static int scheduler_integrated_start(void);


/*

 * ============================================================

 * Boot logging

 * ============================================================

 */

static void boot_log_ok(

const char *subsystem

)

{

serial_write_string(

    "[BITEOS] "

);

serial_write_string(

    subsystem

);

serial_write_string(

    " ........ OK\n"

);

}

#if BITEOS_SELFTEST
static void test_log_ok(

const char *test

)

{

serial_write_string(

    "[TEST] "

);

serial_write_string(

    test

);

serial_write_string(

    " ........ OK\n"

);

}
#endif /* BITEOS_SELFTEST */


uint64_t scheduler_cpu_load_percent(void);

/*

 * ============================================================

 * Scheduler test state

 * ============================================================

 */

static volatile uint8_t scheduler_test_a_hlt_debug_done;

static volatile uint8_t scheduler_test_a_woken;

static volatile uint8_t scheduler_test_a_resume_logged;

static thread_t *scheduler_test_a_thread;
static thread_t *scheduler_test_b_thread;

void ipc_rendezvous_trigger_next_tests(void)
{
    if (scheduler_test_a_thread != 0)
    {
        scheduler_wake_thread_cpu(scheduler_test_a_thread, 0);
    }
    if (scheduler_test_b_thread != 0)
    {
        scheduler_wake_thread_cpu(scheduler_test_b_thread, 1);
    }
    (void)scheduler_integrated_start();
}

static void scheduler_debug_write_hex64(uint64_t value)

{

    static const char hex[] = "0123456789ABCDEF";

serial_write_string("0x");

    for (int i = 15; i >= 0; i--)

    {

        char buffer[2];

        buffer[0] = hex[(value >> (i * 4)) & 0xFULL];

        buffer[1] = 0;

serial_write_string(buffer);

    }

}

static void scheduler_test_a_debug_before_hlt(void)

{

if (scheduler_test_a_hlt_debug_done != 0)

    return;

scheduler_test_a_hlt_debug_done = 1;

uint64_t rflags = 0;

uint64_t cr3 = 0;

uint64_t lapic_ticks = lapic_timer_ticks();

__asm__ __volatile__(

    "pushfq\n"

    "pop %0\n"

    : "=r"(rflags)

    :

    : "memory"

);

__asm__ __volatile__(

    "mov %%cr3, %0"

    : "=r"(cr3)

    :

    : "memory"

);

serial_write_string("[SCHED-DEBUG] A before first HLT\n");

serial_write_string("[SCHED-DEBUG] RFLAGS=");

scheduler_debug_write_hex64(rflags);

serial_write_string(" IF=");

serial_write_string(

    (rflags & (1ULL << 9)) != 0 ? "1" : "0"

);

serial_write_string("\n");

serial_write_string("[SCHED-DEBUG] CR3=");

scheduler_debug_write_hex64(cr3);

serial_write_string("\n");

serial_write_string("[SCHED-DEBUG] LAPIC_TICKS=");

scheduler_debug_write_hex64(lapic_ticks);

serial_write_string("\n");

}

/*

 * ============================================================

 * Scheduler test thread A

 * ============================================================

 *

 * Phase 4.2:

 *

 *   A -> BLOCKED at 20

 *   B -> WAKE A at 40

 *   A -> BLOCKED again at 60

 *

 * ============================================================

 */

static void scheduler_test_a(void)

{

for (;;)

{

    scheduler_test_a_count++;

serial_write_string(

        "[SCHED] A tick\n"

    );

    if (scheduler_test_a_count == 20)

    {

serial_write_string(

            "[SCHED-TEST] A -> BLOCKED\n"

        );

        if (scheduler_block_current() != 0)

        {

serial_write_string(

                "[SCHED-TEST] A BLOCK FAILED\n"

            );

        }

serial_write_string(

            "[SCHED] A before HLT\n"

        );

        __asm__ __volatile__(

            "hlt"

        );

serial_write_string(

            "[SCHED] A after HLT\n"

        );

        continue;

    }

    if (scheduler_test_a_woken &&

        !scheduler_test_a_resume_logged)

    {

        scheduler_test_a_resume_logged = 1;

serial_write_string(

            "[SCHED-TEST] A -> RESUMED after WAKE\n"

        );

    }

    if (scheduler_test_a_woken &&

        scheduler_test_a_count == 60)

    {

serial_write_string(

            "[SCHED-TEST] A -> BLOCKED (idle test)\n"

        );

        if (scheduler_block_current() != 0)

        {

serial_write_string(

                "[SCHED-TEST] A IDLE-BLOCK FAILED\n"

            );

        }

serial_write_string(

            "[SCHED] A before HLT\n"

        );

        __asm__ __volatile__(

            "hlt"

        );

serial_write_string(

            "[SCHED] A after HLT\n"

        );

        continue;

    }

    if ((scheduler_test_a_count % 10) == 0)

    {

biteos_dashboard_update();

    }

scheduler_test_a_debug_before_hlt();

serial_write_string(

        "[SCHED] A before HLT\n"

    );

    __asm__ __volatile__(

        "hlt"

    );

serial_write_string(

        "[SCHED] A after HLT\n"

    );

}

}

/*

 * ============================================================

 * Scheduler test thread B

 * ============================================================

 *

 * B wakes A at 40 and blocks itself at 90.

 *

 * ============================================================

 */

static void scheduler_test_b(void)

{

for (;;)

{

    scheduler_test_b_count++;

serial_write_string(

        "[SCHED] B tick\n"

    );

if (scheduler_test_b_count == 40)

{

serial_write_string(

    "[SCHED-DEBUG] B COUNT == 40 ENTERED\n"

);

serial_write_string(

    "[SCHED-TEST] B -> WAKE A\n"

);

if (scheduler_test_a_thread != 0 &&

scheduler_wake_thread_cpu(

        scheduler_test_a_thread,

        0

    ) == 0)

{

    scheduler_test_a_woken = 1;

serial_write_string(

        "[SCHED-TEST] A -> WOKEN\n"

    );

}

else

{

serial_write_string(

        "[SCHED-TEST] A WAKE FAILED\n"

    );

}

}

    if (scheduler_test_b_count == 90)

{

serial_write_string(

            "[SCHED-TEST] B -> FINISH A/B TEST\n"

        );

/*
 * A is already blocked at count 60.
 *
 * Activate the next scheduler phase:
 *
 *     C/D/E/F -> CPU0
 */

        if (scheduler_rr_activate() != 0)

        {

serial_write_string(

                "[SCHED-RR] activation FAILED\n"

            );

            for (;;)

            {

                __asm__ __volatile__(

                    "cli\n"

                    "hlt"

                );

            }

        }

serial_write_string(

            "[SCHED-TEST] B -> BLOCKED\n"

        );

        if (scheduler_block_current() != 0)

        {

serial_write_string(

                "[SCHED-TEST] B BLOCK FAILED\n"

            );

        }

        __asm__ __volatile__(

            "hlt"

        );

        continue;

    }

if ((scheduler_test_b_count % 10) == 0)

    {

biteos_dashboard_update();

    }

    __asm__ __volatile__(

        "hlt"

    );

}

}

/*

 * ============================================================

 * Scheduler test setup

 * ============================================================

 */

/*
 * ============================================================
 * Real preemptive Round-Robin worker
 * ============================================================
 *
 * Four equal-priority workers run on CPU0.
 *
 * They do NOT voluntarily yield and do NOT HLT during normal
 * execution. The LAPIC scheduler timer must therefore preempt them.
 */

static void scheduler_rr_run(uint32_t index)

{

    cpu_t *cpu = cpu_current();

    if (cpu == 0)

    {

        for (;;)

        {

            __asm__ __volatile__("cli\nhlt");

        }

    }

    if (!scheduler_rr_started)

    {

        scheduler_rr_started = 1;

        scheduler_rr_end_tick =

            cpu->scheduler_ticks +

            SCHED_RR_TEST_TICKS;

        serial_write_string(

            "\n[SCHED-RR] ========================================\n"

            "[SCHED-RR] Real preemptive Round-Robin START\n"

            "[SCHED-RR] CPU=0 priority=0 threads=C,D,E,F\n"

            "[SCHED-RR] end tick="

        );

        scheduler_debug_write_hex64(scheduler_rr_end_tick);

        serial_write_string(

            "\n[SCHED-RR] ========================================\n"

        );

    }

    for (;;)

    {

        for (volatile uint32_t spin = 0;

             spin < 1000;

             spin++)

        {

            __asm__ __volatile__("pause");

        }

        scheduler_rr_count[index]++;

        if (cpu->scheduler_ticks >= scheduler_rr_end_tick)

        {

            if (scheduler_block_current() != 0)

            {

                serial_write_string(

                    "[SCHED-RR] BLOCK FAILED\n"

                );

            }

            else

            {

                scheduler_rr_finished++;

            }

            if (scheduler_rr_finished == SCHED_RR_THREAD_COUNT &&

                !scheduler_rr_done_logged)

            {

                scheduler_rr_done_logged = 1;

                uint64_t min = scheduler_rr_count[0];

                uint64_t max = scheduler_rr_count[0];

                for (uint32_t i = 1;

                     i < SCHED_RR_THREAD_COUNT;

                     i++)

                {

                    if (scheduler_rr_count[i] < min)

                        min = scheduler_rr_count[i];

                    if (scheduler_rr_count[i] > max)

                        max = scheduler_rr_count[i];

                }

                uint64_t spread = max - min;

                serial_write_string(

                    "\n[SCHED-RR] ========================================\n"

                    "[SCHED-RR] PREEMPTIVE ROUND-ROBIN RESULT\n"

                    "[SCHED-RR] ========================================\n"

                    "[SCHED-RR] C="

                );

                scheduler_debug_write_hex64(scheduler_rr_count[0]);

                serial_write_string(" D=");

                scheduler_debug_write_hex64(scheduler_rr_count[1]);

                serial_write_string(" E=");

                scheduler_debug_write_hex64(scheduler_rr_count[2]);

                serial_write_string(" F=");

                scheduler_debug_write_hex64(scheduler_rr_count[3]);

                serial_write_string("\n[SCHED-RR] min=");

                scheduler_debug_write_hex64(min);

                serial_write_string(" max=");

                scheduler_debug_write_hex64(max);

                serial_write_string(" spread=");

                scheduler_debug_write_hex64(spread);

                serial_write_string("\n");

                if (min == 0 || spread > (max / 4))

                {

                    serial_write_string(

                        "[SCHED-RR] FAIRNESS -> FAILED\n"

                    );

                }

                else

                {

                    serial_write_string(

                        "[SCHED-RR] FAIRNESS -> OK\n"

                    );

                }

                serial_write_string(

                    "[SCHED-RR] ========================================\n"

                );

            }

            __asm__ __volatile__("hlt");

            continue;

        }

    }

}

static void scheduler_rr_c(void)

{

    scheduler_rr_run(0);

}

static void scheduler_rr_d(void)

{

    scheduler_rr_run(1);

}

static void scheduler_rr_e(void)

{

    scheduler_rr_run(2);

}

static void scheduler_rr_f(void)

{

    scheduler_rr_run(3);

}

/*
 * ============================================================
 * Activate real Round-Robin test
 * ============================================================
 */

static int scheduler_rr_activate(void)

{

    scheduler_rr_started = 0;

    scheduler_rr_done_logged = 0;

    scheduler_rr_finished = 0;

    scheduler_rr_end_tick = 0;

    for (uint32_t i = 0;

         i < SCHED_RR_THREAD_COUNT;

         i++)

    {

        scheduler_rr_count[i] = 0;

        if (scheduler_rr_threads[i] == 0)

            return -1;

    }

    serial_write_string(

        "\n[SCHED-RR] Activating C/D/E/F on CPU0\n"

    );

    for (uint32_t i = 0;

         i < SCHED_RR_THREAD_COUNT;

         i++)

    {

        if (scheduler_wake_thread_cpu(

                scheduler_rr_threads[i],

                0

            ) != 0)

        {

            serial_write_string(

                "[SCHED-RR] WAKE FAILED\n"

            );

            return -1;

        }

    }

    serial_write_string(

        "[SCHED-RR] C/D/E/F -> READY on CPU0\n"

    );

    return 0;

}

/*
 * Require logical CPUs [0 .. needed-1] to be present and online.
 *
 * Used by scheduler self-tests that exercise multi-CPU affinity /
 * migration. Returning non-zero means the test must be skipped (not
 * treated as a hard failure): single-CPU or narrow -smp boots must
 * not kernel_halt() solely for lacking topology.
 */
static int scheduler_require_online_cpus(uint64_t needed)
{
    for (uint64_t i = 0; i < needed; ++i)
    {
        cpu_t *cpu = cpu_get(i);

        if (cpu == 0 || !cpu->online)
            return -1;
    }

    return 0;
}

static int scheduler_affinity_self_test(void)
{

    /*
     * ============================================================
     * Scheduler CPU affinity self-test
     * ============================================================
     *
     * Validate scheduler-side affinity enforcement:
     *
     *   1. A CPU0-only thread cannot be queued on CPU1.
     *   2. The same thread can be queued on CPU0.
     *   3. A blocked CPU0-only thread cannot be woken on CPU1.
     *   4. The same thread can be woken on CPU0.
     *
     * Successful queue/wake operations are removed immediately so
     * this test does not leave runnable test state behind.
     */

    /*
     * Affinity enforcement is only meaningful with at least two
     * online CPUs. Skip cleanly on narrow boots instead of halt.
     */
    if (scheduler_require_online_cpus(2) != 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] SKIPPED: need >=2 online CPUs\n"
        );

        return 0;
    }

    process_t *process =
        process_create(
            (uint64_t)(uintptr_t)scheduler_test_a
        );

    if (process == 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] process creation FAILED\n"
        );

        return -1;
    }

    thread_t *thread =
        thread_create(process);

    if (thread == 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] thread creation FAILED\n"
        );

        return -1;
    }

    if (thread_set_affinity(thread, 0x1ULL) != 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] set CPU0 affinity FAILED\n"
        );

        return -1;
    }

    thread->state = THREAD_READY;

    /*
     * CPU1 must reject a CPU0-only thread.
     */
    if (scheduler_add_thread_cpu(thread, 1) == 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] add on CPU1 incorrectly accepted\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-AFFINITY] CPU1 rejection -> OK\n"
    );

    /*
     * CPU0 must accept the same thread.
     */
    if (scheduler_add_thread_cpu(thread, 0) != 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] add on CPU0 FAILED\n"
        );

        return -1;
    }

    if (scheduler_remove_thread(thread) != 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] CPU0 removal FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-AFFINITY] CPU0 add/remove -> OK\n"
    );

    thread->state = THREAD_BLOCKED;

    /*
     * CPU1 must reject waking a CPU0-only thread.
     */
    if (scheduler_wake_thread_cpu(thread, 1) == 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] wake on CPU1 incorrectly accepted\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-AFFINITY] CPU1 wake rejection -> OK\n"
    );

    /*
     * CPU0 must accept the wake.
     */
    if (scheduler_wake_thread_cpu(thread, 0) != 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] wake on CPU0 FAILED\n"
        );

        return -1;
    }

    if (scheduler_remove_thread(thread) != 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] post-wake removal FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-AFFINITY] CPU0 wake/remove -> OK\n"
    );

    if (thread_destroy(thread) != 0)
    {
        serial_write_string(
            "[SCHED-AFFINITY] thread cleanup FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-AFFINITY] scheduler affinity -> OK\n"
    );

    return 0;
}

static int scheduler_migration_stress_self_test(void)
{
    /*
     * ============================================================
     * Scheduler migration stress self-test
     * ============================================================
     *
     * Repeatedly migrate one READY thread around all four online
     * CPUs. After every migration verify:
     *
     *   - source queue count decreases to zero
     *   - destination queue count becomes one
     *   - runqueue_linked remains asserted
     *   - the thread remains READY
     *   - the destination respects affinity
     *
     * This is intentionally single-threaded at the test level:
     * the SMP scheduler is already running elsewhere, while this
     * test specifically stresses the migration primitive and its
     * two-queue locking protocol.
     */

    /*
     * Stress walks CPU0..CPU3. Skip when the online topology is
     * narrower than four CPUs; do not hard-halt the boot.
     */
    if (scheduler_require_online_cpus(4) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] SKIPPED: need >=4 online CPUs\n"
        );

        return 0;
    }

    process_t *process =
        process_create(
            (uint64_t)(uintptr_t)scheduler_test_a
        );

    if (process == 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] process creation FAILED\n"
        );

        return -1;
    }

    thread_t *thread =
        thread_create(process);

    if (thread == 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] thread creation FAILED\n"
        );

        return -1;
    }

    if (thread_set_affinity(
            thread,
            0xFULL
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] affinity setup FAILED\n"
        );

        return -1;
    }

    thread->state =
        THREAD_READY;

    if (scheduler_add_thread_cpu(
            thread,
            0
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] initial placement FAILED\n"
        );

        return -1;
    }

    /*
     * 256 complete laps:
     *
     *     0 -> 1 -> 2 -> 3 -> 0
     *
     * 1024 migrations total.
     */
    const uint32_t laps = 256;

    for (uint32_t lap = 0;
         lap < laps;
         lap++)
    {
        const uint32_t path[5] =
        {
            0,
            1,
            2,
            3,
            0
        };

        for (uint32_t step = 0;
             step < 4;
             step++)
        {
            uint32_t from_cpu =
                path[step];

            uint32_t to_cpu =
                path[step + 1];

            if (scheduler_migrate_thread(
                    thread,
                    from_cpu,
                    to_cpu
                ) != 0)
            {
                serial_write_string(
                    "[SCHED-MIGRATION-STRESS] migration FAILED\n"
                );

                return -1;
            }

            if (thread->state != THREAD_READY ||
                thread->runqueue_linked == 0 ||
                !thread_can_run_on_cpu(
                    thread,
                    (uint64_t)to_cpu
                ))
            {
                serial_write_string(
                    "[SCHED-MIGRATION-STRESS] thread invariant FAILED\n"
                );

                return -1;
            }

            if (runqueue_count(
                    &cpu_get((uint64_t)from_cpu)->runqueue
                ) != 0)
            {
                serial_write_string(
                    "[SCHED-MIGRATION-STRESS] source queue count FAILED\n"
                );

                return -1;
            }

            if (runqueue_count(
                    &cpu_get((uint64_t)to_cpu)->runqueue
                ) != 1)
            {
                serial_write_string(
                    "[SCHED-MIGRATION-STRESS] destination queue count FAILED\n"
                );

                return -1;
            }

            if (runqueue_next(
                    &cpu_get((uint64_t)to_cpu)->runqueue
                ) != thread)
            {
                serial_write_string(
                    "[SCHED-MIGRATION-STRESS] destination selection FAILED\n"
                );

                return -1;
            }
        }
    }

    serial_write_string(
        "[SCHED-MIGRATION-STRESS] 1024 migrations -> OK\n"
    );

    /*
     * Final placement is CPU0.
     */
    if (scheduler_remove_thread(
            thread
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] cleanup FAILED\n"
        );

        return -1;
    }

    if (thread->runqueue_linked != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] unlink invariant FAILED\n"
        );

        return -1;
    }

    if (thread_destroy(
            thread
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION-STRESS] thread destroy FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-MIGRATION-STRESS] scheduler migration stress -> OK\n"
    );

    return 0;
}


static int scheduler_multi_queue_smp_stress_self_test(void)
{
    /*
     * ============================================================
     * Multi-queue SMP migration and remote-queue wakeup stress test
     * ============================================================
     *
     * Validates:
     *   1. Opposing-direction multi-queue migration of multiple threads
     *      (testing two-queue CPU-ID lock ordering under opposite-direction
     *      transfers executed sequentially from the BSP).
     *   2. 1024 total migrations across 128 laps across CPU0..CPU3.
     *   3. Remote-queue wakeups under load (64 rounds across 4 cores).
     *   4. Invariant checks: thread states, queue counts, pointers,
     *      and complete clean-up with zero runqueue leakage.
     * ============================================================
     */

    if (scheduler_require_online_cpus(4) != 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] SKIPPED: need >=4 online CPUs\n"
        );
        return 0;
    }

    /*
     * ------------------------------------------------------------
     * Part A: Multi-Queue Migration in Opposing Directions
     * ------------------------------------------------------------
     */
    process_t *proc_fwd = process_create((uint64_t)(uintptr_t)scheduler_test_a);
    process_t *proc_rev = process_create((uint64_t)(uintptr_t)scheduler_test_b);

    if (proc_fwd == 0 || proc_rev == 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] process creation FAILED\n"
        );
        if (proc_fwd != 0) process_destroy(proc_fwd);
        if (proc_rev != 0) process_destroy(proc_rev);
        return -1;
    }

    thread_t *th_fwd = thread_create(proc_fwd);
    thread_t *th_rev = thread_create(proc_rev);

    if (th_fwd == 0 || th_rev == 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] thread creation FAILED\n"
        );
        if (th_fwd != 0) thread_destroy(th_fwd);
        if (th_rev != 0) thread_destroy(th_rev);
        process_destroy(proc_fwd);
        process_destroy(proc_rev);
        return -1;
    }

    if (thread_set_affinity(th_fwd, 0xFULL) != 0 ||
        thread_set_affinity(th_rev, 0xFULL) != 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] affinity setup FAILED\n"
        );
        thread_destroy(th_fwd);
        thread_destroy(th_rev);
        process_destroy(proc_fwd);
        process_destroy(proc_rev);
        return -1;
    }

    th_fwd->state = THREAD_READY;
    th_rev->state = THREAD_READY;

    if (scheduler_add_thread_cpu(th_fwd, 0) != 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] initial fwd placement FAILED\n"
        );
        thread_destroy(th_fwd);
        thread_destroy(th_rev);
        process_destroy(proc_fwd);
        process_destroy(proc_rev);
        return -1;
    }

    if (scheduler_add_thread_cpu(th_rev, 3) != 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] initial rev placement FAILED\n"
        );
        scheduler_remove_thread_cpu(th_fwd, 0);
        thread_destroy(th_fwd);
        thread_destroy(th_rev);
        process_destroy(proc_fwd);
        process_destroy(proc_rev);
        return -1;
    }

    /*
     * 128 complete laps (512 migrations per thread = 1024 total).
     * Forward path: 0 -> 1 -> 2 -> 3 -> 0
     * Reverse path: 3 -> 2 -> 1 -> 0 -> 3
     */
    const uint32_t laps = 128;
    const uint32_t path_fwd[5] = { 0, 1, 2, 3, 0 };
    const uint32_t path_rev[5] = { 3, 2, 1, 0, 3 };

    for (uint32_t lap = 0; lap < laps; lap++)
    {
        for (uint32_t step = 0; step < 4; step++)
        {
            uint32_t from_fwd = path_fwd[step];
            uint32_t to_fwd   = path_fwd[step + 1];

            uint32_t from_rev = path_rev[step];
            uint32_t to_rev   = path_rev[step + 1];

            /*
             * Migrate both threads. Notice that during step 1 and step 3,
             * the two migrations lock the exact same pair of CPUs in
             * opposite directions, directly stressing lock-order deadlock
             * prevention!
             */
            if (scheduler_migrate_thread(th_fwd, from_fwd, to_fwd) != 0)
            {
                serial_write_string(
                    "[SCHED-SMP-STRESS] fwd migration FAILED\n"
                );
                for (uint32_t c = 0; c < 4; c++) {
                    scheduler_remove_thread_cpu(th_fwd, c);
                    scheduler_remove_thread_cpu(th_rev, c);
                }
                thread_destroy(th_fwd);
                thread_destroy(th_rev);
                process_destroy(proc_fwd);
                process_destroy(proc_rev);
                return -1;
            }

            if (scheduler_migrate_thread(th_rev, from_rev, to_rev) != 0)
            {
                serial_write_string(
                    "[SCHED-SMP-STRESS] rev migration FAILED\n"
                );
                for (uint32_t c = 0; c < 4; c++) {
                    scheduler_remove_thread_cpu(th_fwd, c);
                    scheduler_remove_thread_cpu(th_rev, c);
                }
                thread_destroy(th_fwd);
                thread_destroy(th_rev);
                process_destroy(proc_fwd);
                process_destroy(proc_rev);
                return -1;
            }

            /* Invariant verification */
            if (th_fwd->state != THREAD_READY ||
                th_fwd->runqueue_linked == 0 ||
                th_rev->state != THREAD_READY ||
                th_rev->runqueue_linked == 0)
            {
                serial_write_string(
                    "[SCHED-SMP-STRESS] thread invariant FAILED\n"
                );
                for (uint32_t c = 0; c < 4; c++) {
                    scheduler_remove_thread_cpu(th_fwd, c);
                    scheduler_remove_thread_cpu(th_rev, c);
                }
                thread_destroy(th_fwd);
                thread_destroy(th_rev);
                process_destroy(proc_fwd);
                process_destroy(proc_rev);
                return -1;
            }
        }
    }

    serial_write_string(
        "[SCHED-SMP-STRESS] 1024 opposing multi-queue migrations -> OK\n"
    );

    /* Clean up Part A threads (th_fwd on CPU0, th_rev on CPU3) */
    if (scheduler_remove_thread_cpu(th_fwd, 0) != 0 ||
        scheduler_remove_thread_cpu(th_rev, 3) != 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] Part A remove FAILED\n"
        );
        thread_destroy(th_fwd);
        thread_destroy(th_rev);
        process_destroy(proc_fwd);
        process_destroy(proc_rev);
        return -1;
    }

    if (thread_destroy(th_fwd) != 0 || thread_destroy(th_rev) != 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] Part A destroy FAILED\n"
        );
        process_destroy(proc_fwd);
        process_destroy(proc_rev);
        return -1;
    }

    if (process_destroy(proc_fwd) != 0 || process_destroy(proc_rev) != 0)
    {
        serial_write_string(
            "[SCHED-SMP-STRESS] Part A process destroy FAILED\n"
        );
        return -1;
    }

    /*
     * ------------------------------------------------------------
     * Part B: Cross-CPU Runqueue Wakeups under Contention
     *
     * Validates:
     *   - Safe cross-CPU runqueue lock acquisition and thread placement
     *   - Transition from THREAD_BLOCKED to THREAD_READY on remote CPU
     *   - Runqueue linkage integrity and per-CPU count accounting
     *
     * NOTE: This validates the scheduler remote-queue insertion primitive
     * and locking. It does not claim or exercise reschedule IPIs, which
     * are not implemented in scheduler_wake_thread_cpu().
     * ------------------------------------------------------------
     */
    process_t *proc_w[4] = { 0 };
    thread_t  *th_w[4]   = { 0 };

    for (uint32_t i = 0; i < 4; i++)
    {
        proc_w[i] = process_create((uint64_t)(uintptr_t)scheduler_test_a);
        if (proc_w[i] == 0)
        {
            serial_write_string(
                "[SCHED-SMP-STRESS] Part B process create FAILED\n"
            );
            for (uint32_t j = 0; j < i; j++) {
                if (th_w[j]) thread_destroy(th_w[j]);
                if (proc_w[j]) process_destroy(proc_w[j]);
            }
            return -1;
        }

        th_w[i] = thread_create(proc_w[i]);
        if (th_w[i] == 0)
        {
            serial_write_string(
                "[SCHED-SMP-STRESS] Part B thread create FAILED\n"
            );
            for (uint32_t j = 0; j <= i; j++) {
                if (th_w[j]) thread_destroy(th_w[j]);
                if (proc_w[j]) process_destroy(proc_w[j]);
            }
            return -1;
        }

        if (thread_set_affinity(th_w[i], (1ULL << i)) != 0)
        {
            serial_write_string(
                "[SCHED-SMP-STRESS] Part B affinity FAILED\n"
            );
            for (uint32_t j = 0; j <= i; j++) {
                if (th_w[j]) thread_destroy(th_w[j]);
                if (proc_w[j]) process_destroy(proc_w[j]);
            }
            return -1;
        }

        th_w[i]->state = THREAD_BLOCKED;
    }

    const uint32_t wake_rounds = 64;

    for (uint32_t round = 0; round < wake_rounds; round++)
    {
        /* Cross-CPU wakeups: CPU0->CPU1, CPU1->CPU2, CPU2->CPU3, CPU3->CPU0 */
        if (scheduler_wake_thread_cpu(th_w[1], 1) != 0 ||
            scheduler_wake_thread_cpu(th_w[2], 2) != 0 ||
            scheduler_wake_thread_cpu(th_w[3], 3) != 0 ||
            scheduler_wake_thread_cpu(th_w[0], 0) != 0)
        {
            serial_write_string(
                "[SCHED-SMP-STRESS] Part B cross-CPU wake FAILED\n"
            );
            for (uint32_t j = 0; j < 4; j++) {
                scheduler_remove_thread_cpu(th_w[j], j);
                thread_destroy(th_w[j]);
                process_destroy(proc_w[j]);
            }
            return -1;
        }

        for (uint32_t i = 0; i < 4; i++)
        {
            if (th_w[i]->state != THREAD_READY ||
                th_w[i]->runqueue_linked == 0 ||
                runqueue_count(&cpu_get(i)->runqueue) != 1)
            {
                serial_write_string(
                    "[SCHED-SMP-STRESS] Part B wake invariant FAILED\n"
                );
                for (uint32_t j = 0; j < 4; j++) {
                    scheduler_remove_thread_cpu(th_w[j], j);
                    thread_destroy(th_w[j]);
                    process_destroy(proc_w[j]);
                }
                return -1;
            }

            if (scheduler_remove_thread_cpu(th_w[i], i) != 0)
            {
                serial_write_string(
                    "[SCHED-SMP-STRESS] Part B remove after wake FAILED\n"
                );
                for (uint32_t j = 0; j < 4; j++) {
                    scheduler_remove_thread_cpu(th_w[j], j);
                    thread_destroy(th_w[j]);
                    process_destroy(proc_w[j]);
                }
                return -1;
            }

            th_w[i]->state = THREAD_BLOCKED;
        }
    }

    serial_write_string(
        "[SCHED-SMP-STRESS] 256 remote-queue wakeups -> OK\n"
    );

    /* Destroy Part B threads and processes */
    for (uint32_t i = 0; i < 4; i++)
    {
        if (thread_destroy(th_w[i]) != 0)
        {
            serial_write_string(
                "[SCHED-SMP-STRESS] Part B thread destroy FAILED\n"
            );
            return -1;
        }

        if (process_destroy(proc_w[i]) != 0)
        {
            serial_write_string(
                "[SCHED-SMP-STRESS] Part B process destroy FAILED\n"
            );
            return -1;
        }
    }

    /*
     * ------------------------------------------------------------
     * Part C: Final Clean-up & Runqueue Verification
     * ------------------------------------------------------------
     */
    for (uint32_t i = 0; i < 4; i++)
    {
        if (runqueue_count(&cpu_get(i)->runqueue) != 0)
        {
            serial_write_string(
                "[SCHED-SMP-STRESS] final queue count residual FAILED\n"
            );
            return -1;
        }
    }

    serial_write_string(
        "[SCHED-SMP-STRESS] scheduler multi-queue SMP stress -> OK\n"
    );

    return 0;
}



static int scheduler_migration_self_test(void)
{
    /*
     * ============================================================
     * Scheduler thread migration self-test
     * ============================================================
     *
     * Validate movement between per-CPU runqueues:
     *
     *   CPU0 -> CPU1 -> CPU2 -> CPU0
     *
     * Also verify that affinity blocks a migration to a CPU that
     * is outside the thread's affinity mask.
     */

    /*
     * Migration path is CPU0 -> CPU1 -> CPU2 -> CPU0, so three
     * online CPUs are required. Skip on narrower SMP configs.
     */
    if (scheduler_require_online_cpus(3) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] SKIPPED: need >=3 online CPUs\n"
        );

        return 0;
    }

    process_t *process =
        process_create(
            (uint64_t)(uintptr_t)scheduler_test_a
        );

    if (process == 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] process creation FAILED\n"
        );

        return -1;
    }

    thread_t *thread =
        thread_create(process);

    if (thread == 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] thread creation FAILED\n"
        );

        return -1;
    }

    if (thread_set_affinity(
            thread,
            0x7ULL
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] affinity setup FAILED\n"
        );

        return -1;
    }

    thread->state =
        THREAD_READY;

    if (scheduler_add_thread_cpu(
            thread,
            0
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] CPU0 placement FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-MIGRATION] CPU0 placement -> OK\n"
    );

    if (scheduler_migrate_thread(
            thread,
            0,
            1
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] CPU0 -> CPU1 FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-MIGRATION] CPU0 -> CPU1 -> OK\n"
    );

    if (scheduler_migrate_thread(
            thread,
            1,
            2
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] CPU1 -> CPU2 FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-MIGRATION] CPU1 -> CPU2 -> OK\n"
    );

    /*
     * Remove CPU1 from the affinity mask.
     * CPU2 -> CPU1 must now be rejected without moving the thread.
     */
    if (thread_set_affinity(
            thread,
            0x5ULL
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] restricted affinity setup FAILED\n"
        );

        return -1;
    }

    if (scheduler_migrate_thread(
            thread,
            2,
            1
        ) == 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] affinity rejection FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-MIGRATION] affinity rejection -> OK\n"
    );

    if (thread_set_affinity(
            thread,
            0x7ULL
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] affinity restore FAILED\n"
        );

        return -1;
    }

    if (scheduler_migrate_thread(
            thread,
            2,
            0
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] CPU2 -> CPU0 FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-MIGRATION] CPU2 -> CPU0 -> OK\n"
    );

    if (scheduler_remove_thread(
            thread
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] CPU0 cleanup FAILED\n"
        );

        return -1;
    }

    if (thread_destroy(
            thread
        ) != 0)
    {
        serial_write_string(
            "[SCHED-MIGRATION] thread cleanup FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "[SCHED-MIGRATION] scheduler migration -> OK\n"
    );

    return 0;
}



static void scheduler_integrated_worker_run(uint32_t index)
{
    if (index >= SCHED_INTEGRATED_WORKER_COUNT)
    {
        for (;;)
            __asm__ __volatile__("hlt");
    }

    for (;;)
    {
        scheduler_integrated_worker_count[index]++;

        /*
         * Periodically block the current worker. The controller
         * wakes it on the worker's own CPU, exercising the real
         * block/wake path without voluntary yielding.
         */
        if ((scheduler_integrated_worker_count[index] %
             SCHED_INTEGRATED_BLOCK_PERIOD) == 0)
        {
            int block_res = scheduler_block_current();
            if (block_res != 0)
            {
                scheduler_integrated_invariant_failures++;
                serial_write_string("[BITEOS-INTEGRATED] WORKER BLOCK FAILED: worker=");
                serial_write_u64((uint64_t)index);
                serial_write_string("\n");
            }

            /*
             * Wait until this worker is descheduled and subsequently
             * woken back by the controller. Prevents calling
             * scheduler_block_current() repeatedly while already BLOCKED.
             */
            cpu_t *cpu = cpu_current();
            thread_t *self = (cpu != 0) ? cpu->current : 0;

            while (self != 0 && self->state != THREAD_RUNNING)
            {
                __asm__ __volatile__("hlt");
            }
        } 

        __asm__ __volatile__("pause");
    }
}

static void scheduler_integrated_worker0(void)
{
    scheduler_integrated_worker_run(0);
}

static void scheduler_integrated_worker1(void)
{
    scheduler_integrated_worker_run(1);
}

static void scheduler_integrated_worker2(void)
{
    scheduler_integrated_worker_run(2);
}

static void scheduler_integrated_worker3(void)
{
    scheduler_integrated_worker_run(3);
}

static void scheduler_integrated_migration_target_run(void)
{
    /*
     * The controller deliberately wakes this thread before each
     * migration sequence. Once scheduled, it returns to BLOCKED so
     * the next cycle can start from a known state.
     */
    for (;;)
    {
        int block_res = scheduler_block_current();
        if (block_res != 0)
        {
            scheduler_integrated_invariant_failures++;
            serial_write_string("[BITEOS-INTEGRATED] TARGET BLOCK FAILED\n");
        }

        /*
         * Wait until this thread is descheduled and subsequently
         * woken back to THREAD_RUNNING by the controller.
         * This prevents calling scheduler_block_current() again
         * on spurious IRQs while already in THREAD_BLOCKED state.
         */
        cpu_t *cpu = cpu_current();
        thread_t *self = (cpu != 0) ? cpu->current : 0;

        while (self != 0 && self->state != THREAD_RUNNING)
        {
            __asm__ __volatile__("hlt");
        }
    }
}

static void scheduler_integrated_controller_run(void)
{
    cpu_t *cpu = cpu_current();

    if (cpu == 0)
    {
        for (;;)
            __asm__ __volatile__("cli\nhlt");
    }

    scheduler_integrated_started = 1;
    scheduler_integrated_end_tick =
        cpu->scheduler_ticks + SCHED_INTEGRATED_TEST_TICKS;

    serial_write_string(
        "\n[BITEOS-INTEGRATED] ========================================\n"
        "[BITEOS-INTEGRATED] SMP scheduler integration START\n"
        "[BITEOS-INTEGRATED] CPUs=4 duration="
    );
    serial_write_u64(
        SCHED_INTEGRATED_TEST_TICKS
    );
    serial_write_string(
        " scheduler ticks\n"
        "[BITEOS-INTEGRATED] workload + block/wake + migration\n"
        "[BITEOS-INTEGRATED] ========================================\n"
    );

    while (cpu->scheduler_ticks < scheduler_integrated_end_tick)
    {
        /* Cross-CPU wake attempts for all four workers. */
        for (uint32_t i = 0; i < SCHED_INTEGRATED_WORKER_COUNT; i++)
        {
            thread_t *worker = scheduler_integrated_workers[i];

            if (worker != 0 && worker->state == THREAD_BLOCKED)
            {
                if (scheduler_wake_thread_cpu(worker, i) == 0)
                {
                    scheduler_integrated_wake_count++;
                }
            }
        }

        /*
         * Migration target starts blocked. Wake it on CPU0 and,
         * while it is READY, move it through all four runqueues.
         */
        thread_t *target = scheduler_integrated_migration_target;

        if (target != 0 && target->state == THREAD_BLOCKED)
        {
            if (scheduler_wake_thread_cpu(target, 0) == 0)
            {
                scheduler_integrated_wake_count++;

                const uint32_t path[5] = { 0, 1, 2, 3, 0 };

                for (uint32_t step = 0; step < 4; step++)
                {
                    uint32_t from_cpu = path[step];
                    uint32_t to_cpu = path[step + 1];

                    scheduler_integrated_migration_attempts++;

                    if (scheduler_migrate_thread(
                            target,
                            from_cpu,
                            to_cpu
                        ) == 0)
                    {
                        scheduler_integrated_migration_count++;

                        if (target->state != THREAD_READY ||
    target->runqueue_linked == 0 ||
    !thread_can_run_on_cpu(
        target,
        (uint64_t)to_cpu
    ))
{ 
    scheduler_integrated_invariant_failures++;

    serial_write_string(
        "[BITEOS-INTEGRATED] MIGRATION INVARIANT FAILED: "
    );

    serial_write_string("state=");

    serial_write_u64(
        (uint64_t)target->state
    );

    serial_write_string(" linked=");

    serial_write_u64(
        (uint64_t)target->runqueue_linked
    );

    serial_write_string(" affinity=");

    scheduler_debug_write_hex64(
        target->affinity_mask
    );

    serial_write_string(" expected_cpu=");

    serial_write_u64(
        (uint64_t)to_cpu
    );

    serial_write_string("\n");
}
                    }
                }
            }
        }

        /*
         * Keep the controller itself preemptible and let the LAPIC
         * timer provide the actual scheduler clock.
         */
        __asm__ __volatile__("pause");
    }

    scheduler_integrated_finished = 1;

    serial_write_string(
        "[BITEOS-INTEGRATED] ========================================\n"
        "[BITEOS-INTEGRATED] RESULT\n"
        "[BITEOS-INTEGRATED] ========================================\n"
        "[BITEOS-INTEGRATED] migration attempts = "
    );
    scheduler_debug_write_hex64(
        scheduler_integrated_migration_attempts
    );
    serial_write_string(
        "\n[BITEOS-INTEGRATED] migrations completed = "
    );
    scheduler_debug_write_hex64(
        scheduler_integrated_migration_count
    );
    serial_write_string(
        "\n[BITEOS-INTEGRATED] wakeups completed = "
    );
    scheduler_debug_write_hex64(
        scheduler_integrated_wake_count
    );
    serial_write_string(
        "\n[BITEOS-INTEGRATED] invariant failures = "
    );
    scheduler_debug_write_hex64(
        scheduler_integrated_invariant_failures
    );
    serial_write_string(
        "\n"
    );

    if (scheduler_integrated_migration_count == 0 ||
        scheduler_integrated_wake_count == 0 ||
        scheduler_integrated_invariant_failures != 0)
    {
        serial_write_string(
            "[BITEOS-INTEGRATED] RESULT -> FAILED\n"
        );
    }
    else
    {
        serial_write_string(
            "[BITEOS-INTEGRATED] RESULT -> OK\n"
        );
        smp_concurrent_test_run();
    }

    /* Controller no longer participates after the test. */
    if (scheduler_block_current() != 0)
    {
        scheduler_integrated_invariant_failures++;
        serial_write_string("[BITEOS-INTEGRATED] CONTROLLER BLOCK FAILED\n");
    }

    for (;;)
        __asm__ __volatile__("hlt");
}

static int scheduler_integrated_start(void)
{
    /*
     * Integrated SMP workload pins one worker per CPU across
     * CPU0..CPU3. Skip when fewer than four CPUs are online.
     * (Caller already ignores the return code; keep skip explicit.)
     */
    if (scheduler_require_online_cpus(4) != 0)
    {
        serial_write_string(
            "[BITEOS-INTEGRATED] SKIPPED: need >=4 online CPUs\n"
        );
        return 0;
    }

    process_t *processes[SCHED_INTEGRATED_WORKER_COUNT + 2] = { 0 };

    processes[0] = process_create(
        (uint64_t)(uintptr_t)scheduler_integrated_worker0
    );
    processes[1] = process_create(
        (uint64_t)(uintptr_t)scheduler_integrated_worker1
    );
    processes[2] = process_create(
        (uint64_t)(uintptr_t)scheduler_integrated_worker2
    );
    processes[3] = process_create(
        (uint64_t)(uintptr_t)scheduler_integrated_worker3
    );
    processes[4] = process_create(
        (uint64_t)(uintptr_t)scheduler_integrated_migration_target_run
    );
    processes[5] = process_create(
        (uint64_t)(uintptr_t)scheduler_integrated_controller_run
    );

    for (uint32_t i = 0; i < SCHED_INTEGRATED_WORKER_COUNT + 2; i++)
    {
        if (processes[i] == 0)
        {
            serial_write_string(
                "[BITEOS-INTEGRATED] process creation FAILED\n"
            );
            return -1;
        }
    }

    for (uint32_t i = 0; i < SCHED_INTEGRATED_WORKER_COUNT; i++)
    {
        scheduler_integrated_workers[i] =
            thread_create(processes[i]);

        if (scheduler_integrated_workers[i] == 0)
        {
            serial_write_string(
                "[BITEOS-INTEGRATED] worker creation FAILED\n"
            );
            return -1;
        }

        scheduler_integrated_workers[i]->priority = 0;
        scheduler_integrated_workers[i]->state = THREAD_READY;

        if (thread_set_affinity(
                scheduler_integrated_workers[i],
                (1ULL << i)
            ) != 0)
        {
            serial_write_string(
                "[BITEOS-INTEGRATED] worker affinity FAILED\n"
            );
            return -1;
        }
    }

    scheduler_integrated_migration_target =
        thread_create(processes[4]);

    scheduler_integrated_controller =
        thread_create(processes[5]);

    if (scheduler_integrated_migration_target == 0 ||
        scheduler_integrated_controller == 0)
    {
        serial_write_string(
            "[BITEOS-INTEGRATED] control thread creation FAILED\n"
        );
        return -1;
    }

    /*
     * Keep the migration target runnable but below the real workers
     * and controller. This prevents it from becoming CPU->current
     * while the controller is testing READY-thread migration.
     *
     * Priority 0 = highest, 63 = lowest.
     */
    scheduler_integrated_migration_target->priority = 63;
    scheduler_integrated_migration_target->state = THREAD_BLOCKED;

    if (thread_set_affinity(
            scheduler_integrated_migration_target,
            0xFULL
        ) != 0)
    {
        serial_write_string(
            "[BITEOS-INTEGRATED] migration affinity FAILED\n"
        );
        return -1;
    }

    scheduler_integrated_controller->priority = 0;
    scheduler_integrated_controller->state = THREAD_READY;

    if (thread_set_affinity(
            scheduler_integrated_controller,
            0x1ULL
        ) != 0)
    {
        serial_write_string(
            "[BITEOS-INTEGRATED] controller affinity FAILED\n"
        );
        return -1;
    }

    for (uint32_t i = 0; i < SCHED_INTEGRATED_WORKER_COUNT; i++)
    {
        scheduler_integrated_worker_count[i] = 0;

        if (scheduler_add_thread_cpu(
                scheduler_integrated_workers[i],
                i
            ) != 0)
        {
            serial_write_string(
                "[BITEOS-INTEGRATED] worker placement FAILED\n"
            );
            return -1;
        }
    }

    if (scheduler_add_thread_cpu(
            scheduler_integrated_controller,
            0
        ) != 0)
    {
        serial_write_string(
            "[BITEOS-INTEGRATED] controller placement FAILED\n"
        );
        return -1;
    }

    scheduler_integrated_wake_count = 0;
    scheduler_integrated_migration_count = 0;
    scheduler_integrated_migration_attempts = 0;
    scheduler_integrated_invariant_failures = 0;
    scheduler_integrated_started = 0;
    scheduler_integrated_finished = 0;
    scheduler_integrated_end_tick = 0;

    serial_write_string(
        "[BITEOS-INTEGRATED] workload installed on CPU0-CPU3 -> OK\n"
    );

    return 0;
}

static int scheduler_self_test_setup(void)

{

    scheduler_test_a_count = 0;

    scheduler_test_a_hlt_debug_done = 0;

    scheduler_test_b_count = 0;

    scheduler_test_a_woken = 0;

    scheduler_test_a_resume_logged = 0;

    scheduler_rr_started = 0;

    scheduler_rr_done_logged = 0;

    scheduler_rr_finished = 0;

    scheduler_rr_end_tick = 0;

    for (uint32_t i = 0;

         i < SCHED_RR_THREAD_COUNT;

         i++)

    {

        scheduler_rr_count[i] = 0;

        scheduler_rr_threads[i] = 0;

    }

    process_t *process_a = process_create(

        (uint64_t)(uintptr_t)scheduler_test_a

    );

    process_t *process_b = process_create(

        (uint64_t)(uintptr_t)scheduler_test_b

    );

    process_t *process_c = process_create(

        (uint64_t)(uintptr_t)scheduler_rr_c

    );

    process_t *process_d = process_create(

        (uint64_t)(uintptr_t)scheduler_rr_d

    );

    process_t *process_e = process_create(

        (uint64_t)(uintptr_t)scheduler_rr_e

    );

    process_t *process_f = process_create(

        (uint64_t)(uintptr_t)scheduler_rr_f

    );

    if (process_a == 0 ||

        process_b == 0 ||

        process_c == 0 ||

        process_d == 0 ||

        process_e == 0 ||

        process_f == 0)

    {

        return -1;

    }

    thread_t *thread_a = thread_create(process_a);

    thread_t *thread_b = thread_create(process_b);

    thread_t *thread_c = thread_create(process_c);

    thread_t *thread_d = thread_create(process_d);

    thread_t *thread_e = thread_create(process_e);

    thread_t *thread_f = thread_create(process_f);

    if (thread_a == 0 ||

        thread_b == 0 ||

        thread_c == 0 ||

        thread_d == 0 ||

        thread_e == 0 ||

        thread_f == 0)

    {

        return -1;

    }

    scheduler_test_a_thread = thread_a;
    scheduler_test_b_thread = thread_b;

    scheduler_rr_threads[0] = thread_c;
    scheduler_rr_threads[1] = thread_d;
    scheduler_rr_threads[2] = thread_e;
    scheduler_rr_threads[3] = thread_f;

    thread_a->priority = 0;
    thread_b->priority = 0;
    thread_c->priority = 0;
    thread_d->priority = 0;
    thread_e->priority = 0;
    thread_f->priority = 0;

    /*
     * A/B/C/D/E/F start BLOCKED.
     * A and B are activated later after the Real Ring 3 IPC rendezvous test passes.
     */
    thread_a->state = THREAD_BLOCKED;
    thread_b->state = THREAD_BLOCKED;
    thread_c->state = THREAD_BLOCKED;
    thread_d->state = THREAD_BLOCKED;
    thread_e->state = THREAD_BLOCKED;
    thread_f->state = THREAD_BLOCKED;

    serial_write_string(
        "[SCHED] A/B test threads created BLOCKED\n"
    );
    serial_write_string(
        "[SCHED-RR] C/D/E/F created BLOCKED\n"
    );

    return 0;

}

static void kernel_halt(void)

{

for (;;)

{

    __asm__ __volatile__(

        "cli\n"

        "hlt"

    );

}

}


/*
 * Optional boot self-test gate (Makefile BITEOS_SELFTEST).
 * The tested expression is evaluated ONLY when the suite is enabled,
 * so production boots do not run or halt on the optional suite.
 */
#if BITEOS_SELFTEST
#define biteos_selftest_check(call, fail_msg) \
    do { \
        if ((call) != 0) { \
            serial_write_string(fail_msg); \
            kernel_halt(); \
        } \
    } while (0)
#else
#define biteos_selftest_check(call, fail_msg) \
    do { /* suite compiled out — call not evaluated */ } while (0)
#endif




/*

 * ============================================================

 * VGA decimal helper

 * ============================================================

 */

static void vga_print_u64_at(

uint8_t x,

uint8_t y,

uint64_t value,

unsigned char color

)

{

char buffer[21];

int length = 0;

if (value == 0)

{

vga_put_at(

        x,

        y,

        '0',

        color

    );

    return;

}

while (value != 0 &&

       length < 20)

{

    buffer[length++] =

        (char)('0' + (value % 10));

    value /= 10;

}

for (int i = 0; i < length; i++)

{

vga_put_at(

        (uint8_t)(x + i),

        y,

        buffer[length - 1 - i],

        color

    );

}

}

/*

 * ============================================================

 * VGA hexadecimal helper

 * ============================================================

 */

static void vga_print_hex64_at(

uint8_t x,

uint8_t y,

uint64_t value,

unsigned char color

)

{

static const char hex[] =

    "0123456789ABCDEF";

vga_put_at(

    x,

    y,

    '0',

    color

);

vga_put_at(

    (uint8_t)(x + 1),

    y,

    'x',

    color

);

for (int i = 0; i < 16; i++)

{

    int shift =

        60 - (i * 4);

vga_put_at(

        (uint8_t)(x + 2 + i),

        y,

        hex[

            (value >> shift) & 0xFULL

        ],

        color

    );

}

}

/*

 * ============================================================

 * Dashboard initialization

 * ============================================================

 *

 * VGA 80x25

 *

 * Layout:

 *

 *  0  header

 *  1  title

 *  2  subtitle

 *  3  header

 *  4  blank

 *  5  BOOT

 *  6  boot status

 *  7  boot status

 *  8  boot status

 *  9  boot status

 * 10  boot status

 * 11  boot status

 * 12  blank

 * 13  separator

 * 14  SYSTEM STATUS

 * 15  CPU / TID

 * 16  STATE / PRIORITY

 * 17  TICKS

 * 18  SWITCHES

 * 19  NO-SWITCH

 * 20  RUNQUEUE

 * 21  READY

 * 22  BITMAP

 * 23  SCHEDULER

 * 24  footer

 *

 * ============================================================

 */

static void biteos_dashboard_init(void)

{

vga_clear();

/*

 * ========================================================

 * Header

 * ========================================================

 */

vga_print_at(

    0,

    0,

    "==============================================================================",

    0x0B

);

vga_print_at(

    34,

    1,

    "BITEOS",

    0x0F

);

vga_print_at(

    29,

    2,

    "MicroKernel x86_64",

    0x07

);

vga_print_at(

    0,

    3,

    "==============================================================================",

    0x0B

);

/*

 * ========================================================

 * Boot

 * ========================================================

 */

vga_print_at(

    2,

    5,

    "BOOT",

    0x0E

);

vga_print_at(

    4,

    6,

    "Multiboot2",

    0x07

);

vga_print_at(

    17,

    6,

    "[ OK ]",

    0x0A

);

vga_print_at(

    30,

    6,

    "PMM",

    0x07

);

vga_print_at(

    42,

    6,

    "[ OK ]",

    0x0A

);

vga_print_at(

    4,

    7,

    "VMM",

    0x07

);

vga_print_at(

    17,

    7,

    "[ OK ]",

    0x0A

);

vga_print_at(

    30,

    7,

    "Heap",

    0x07

);

vga_print_at(

    42,

    7,

    "[ OK ]",

    0x0A

);

vga_print_at(

    4,

    8,

    "GDT",

    0x07

);

vga_print_at(

    17,

    8,

    "[ OK ]",

    0x0A

);

vga_print_at(

    30,

    8,

    "IDT",

    0x07

);

vga_print_at(

    42,

    8,

    "[ OK ]",

    0x0A

);

vga_print_at(

    4,

    9,

    "PIC",

    0x07

);

vga_print_at(

    17,

    9,

    "[ OK ]",

    0x0A

);

vga_print_at(

    30,

    9,

    "Timer",

    0x07

);

vga_print_at(

    42,

    9,

    "[ OK ]",

    0x0A

);

vga_print_at(

    4,

    10,

    "Keyboard",

    0x07

);

vga_print_at(

    17,

    10,

    "[ OK ]",

    0x0A

);

vga_print_at(

    30,

    10,

    "CPU Manager",

    0x07

);

vga_print_at(

    42,

    10,

    "[ OK ]",

    0x0A

);

vga_print_at(

    4,

    11,

    "Context",

    0x07

);

vga_print_at(

    17,

    11,

    "[ OK ]",

    0x0A

);

vga_print_at(

    30,

    11,

    "Scheduler",

    0x07

);

vga_print_at(

    42,

    11,

    "[ OK ]",

    0x0A

);

/*

 * ========================================================

 * Separator

 * ========================================================

 */

vga_print_at(

    0,

    13,

    "------------------------------------------------------------------------------",

    0x0B

);

/*

 * ========================================================

 * System Status

 * ========================================================

 */

vga_print_at(

    2,

    14,

    "SYSTEM STATUS",

    0x0E

);

vga_print_at(

    4,

    15,

    "CPU       :",

    0x07

);

vga_print_at(

    27,

    15,

    "TID       :",

    0x07

);

vga_print_at(

    4,

    16,

    "STATE     :",

    0x07

);

vga_print_at(

    27,

    16,

    "PRIORITY  :",

    0x07

);

vga_print_at(

    4,

    17,

    "TICKS     :",

    0x07

);

vga_print_at(

    4,

    18,

    "SWITCHES  :",

    0x07

);

vga_print_at(

    4,

    19,

    "NO-SWITCH :",

    0x07

);

/*

 * ========================================================

 * Runqueue

 * ========================================================

 */

vga_print_at(

    2,

    20,

    "RUNQUEUE",

    0x0E

);

vga_print_at(

    4,

    21,

    "READY     :",

    0x07

);

vga_print_at(

    27,

    21,

    "BITMAP    :",

    0x07

);

vga_print_at(

    4,

    22,

    "SCHEDULER :",

    0x07

);

vga_print_at(

    17,

    22,

    "RUNNING",

    0x0A

);

/*

 * ========================================================

 * Footer

 * ========================================================

 */

vga_print_at(

    0,

    24,

    "==============================================================================",

    0x0B

);

}

/*

 * ============================================================

 * Dashboard dynamic update

 * ============================================================

 */

void biteos_dashboard_update(void)

{

cpu_t *cpu =

cpu_current();

if (cpu == 0)

{

    return;

}

thread_t *current =

    cpu->current;

/*

 * ========================================================

 * CPU

 * ========================================================

 */

vga_print_u64_at(

    16,

    15,

    cpu->id,

    0x0F

);

vga_print_at(

    39,

    15,

    "    ",

    0x07

);

/*

 * ========================================================

 * TID

 * ========================================================

 */

if (current != 0)

{

vga_print_u64_at(

        39,

        15,

        current->tid,

        0x0F

    );

}

else

{

vga_print_at(

        39,

        15,

        "0",

        0x0F

    );

}

/*

 * ========================================================

 * State

 * ========================================================

 *

 * cpu->current viene impostato dal scheduler solamente

 * quando il thread target è RUNNING.

 */

vga_print_at(

    16,

    16,

    "        ",

    0x07

);

if (current != 0 &&

    current->is_idle)

{

vga_print_at(

        16,

        16,

        "IDLE",

        0x0E

    );

}

else if (current != 0)

{

vga_print_at(

        16,

        16,

        "RUNNING",

        0x0A

    );

}

else

{

vga_print_at(

        16,

        16,

        "NONE",

        0x0E

    );

}

/*

 * ========================================================

 * Priority

 * ========================================================

 */

vga_print_at(

    39,

    16,

    "        ",

    0x07

);

if (current != 0)

{

vga_print_u64_at(

        39,

        16,

        current->priority,

        0x0F

    );

}

else

{

vga_print_at(

        39,

        16,

        "0",

        0x0F

    );

}

/*

 * ========================================================

 * Scheduler ticks

 * ========================================================

 */

vga_print_at(

    16,

    17,

    "                    ",

    0x07

);

vga_print_u64_at(

    16,

    17,

    cpu->scheduler_ticks,

    0x0F

);

/*

 * ========================================================

 * Context switches

 * ========================================================

 */

vga_print_at(

    16,

    18,

    "                    ",

    0x07

);

vga_print_u64_at(

    16,

    18,

    cpu->context_switches,

    0x0F

);

/*

 * ========================================================

 * No-switches

 * ========================================================

 */

vga_print_at(

    16,

    19,

    "                    ",

    0x07

);

vga_print_u64_at(

    16,

    19,

    cpu->no_switches,

    0x0F

);

/*

 * ========================================================

 * Ready count

 * ========================================================

 *

 * La runqueue mantiene anche il thread corrente linked.

 *

 * Quindi:

 *

 *     READY = runqueue.count - current

 *

 * ========================================================

 */

uint64_t ready_count =

    cpu->runqueue.count;

if (current != 0 &&

    !current->is_idle &&

    ready_count > 0)

{

    ready_count--;

}

vga_print_at(

    16,

    21,

    "        ",

    0x07

);

vga_print_u64_at(

    16,

    21,

    ready_count,

    0x0F

);

/*

 * ========================================================

 * Priority bitmap

 * ========================================================

 */

vga_print_hex64_at(

    39,

    21,

    cpu->runqueue.priority_bitmap,

    0x0F

);

/*

 * ========================================================

 * Scheduler state

 * ========================================================

 */

vga_print_at(

    17,

    22,

    "       ",

    0x07

);

if (current != 0 &&

    current->is_idle)

{

vga_print_at(

        17,

        22,

        "IDLE",

        0x0E

    );

}

else if (current != 0)

{

vga_print_at(

        17,

        22,

        "RUNNING",

        0x0A

    );

}

else

{

vga_print_at(

        17,

        22,

        "NONE",

        0x0E

    );

}

/*

 * ========================================================

 * CPU utilization

 * ========================================================

 */

uint64_t cpu_load =

scheduler_cpu_load_percent();

vga_print_at(

    17,

    23,

    "LOAD",

    0x0B

);

vga_print_at(

    30,

    23,

    "   ",

    0x07

);

/*

 * Print the percentage without libc.

 */

if (cpu_load >= 100)

{

vga_put_at(

        30,

        23,

        '1',

        0x0B

    );

vga_put_at(

        31,

        23,

        '0',

        0x0B

    );

vga_put_at(

        32,

        23,

        '0',

        0x0B

    );

}

else

{

vga_put_at(

        30,

        23,

        (char)(

            '0' +

            (cpu_load / 10)

        ),

        0x0B

    );

vga_put_at(

        31,

        23,

        (char)(

            '0' +

            (cpu_load % 10)

        ),

        0x0B

    );

vga_put_at(

        32,

        23,

        '%',

        0x0B

    );

}

}

/*

 * ============================================================

 * Kernel main

 * ============================================================

 */

void kernel_main(

uint64_t magic,

uint64_t multiboot_info

)

{

/*

 * ========================================================

 * Serial

 * ========================================================

 */

serial_init();

serial_write_string(

    "[BITEOS] Boot\n"

);

#if BITEOS_SELFTEST
serial_write_string(

    "[BITEOS] self-test suite ENABLED (BITEOS_SELFTEST=1)\n"

);
#else
serial_write_string(

    "[BITEOS] self-test suite DISABLED (production init)\n"

);
#endif


/*

 * ========================================================

 * Multiboot2

 * ========================================================

 */

if (magic !=

    MULTIBOOT2_BOOTLOADER_MAGIC)

{

serial_write_string(

        "Errore: Multiboot2 non valido\n"

    );

kernel_halt();

}

boot_log_ok(

    "Multiboot2"

);

/*

 * ========================================================

 * Atomic Subsystem

 * ========================================================

 *

 * Verify the low-level atomic primitives before they are

 * used by the SMP synchronization layer.

 */

biteos_selftest_check(atomic_self_test(), "ATOMIC: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Atomic self-test"

);
#endif



/*

 * ========================================================

 * Spinlock Subsystem

 * ========================================================

 *

 * Validate the SMP synchronization primitive before

 * scheduler/runqueue code starts depending on it.

 */

biteos_selftest_check(spinlock_self_test(), "SPINLOCK: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Spinlock self-test"

);
#endif



/*

 * ========================================================

 * CPU Topology

 * ========================================================

 *

 * Discover the BSP CPU and the hardware logical CPU

 * topology.

 *

 * This does NOT start additional CPUs yet.

 */

if (cpuid_init() != 0)

{

serial_write_string(

        "CPU: CPUID initialization FAILED\n"

    );

kernel_halt();

}

biteos_selftest_check(cpuid_self_test(), "CPU: CPUID SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "CPUID topology self-test"

);
#endif



/*

 * ========================================================

 * ACPI / MADT CPU Discovery

 * ========================================================

 *

 * Discover the firmware-reported CPU topology through:

 *

 *     Multiboot2 -> RSDP -> XSDT/RSDT -> MADT

 *

 * This phase only discovers CPUs.

 * AP startup is performed later by smp_init().

 */

if (acpi_init(

        multiboot_info

    ) != 0)

{

serial_write_string(

        "ACPI: initialization FAILED\n"

    );

kernel_halt();

}

biteos_selftest_check(acpi_self_test(), "ACPI: self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "ACPI / MADT CPU discovery"

);
#endif



/*

 * ========================================================

 * Local APIC

 * ========================================================

 *

 * Enable and validate the BSP Local APIC.

 *

 * ACPI/MADT CPU discovery is already complete here.

 *

 * AP startup is intentionally deferred until:

 *

 *     INIT -> SIPI -> SIPI

 *

 * ========================================================

 */

if (apic_init() != 0)

{

serial_write_string(

        "[APIC] initialization FAILED\n"

    );

kernel_halt();

}

biteos_selftest_check(apic_self_test(), "[APIC] self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Local APIC"

);
#endif



/*

 * ========================================================

 * TSS

 * ========================================================

 */

serial_write_string(

    "Inizializzazione TSS...\n"

);

tss_init_bootstrap();

boot_log_ok(

    "TSS"

);

/*

 * ========================================================

 * GDT

 * ========================================================

 */

gdt_init();

boot_log_ok(

    "GDT"

);

/*

 * ========================================================

 * IDT

 * ========================================================

 */

idt_init();

boot_log_ok(

    "IDT"

);

/*

 * ========================================================

 * PMM

 * ========================================================

 */

serial_write_string(

    "PMM inizializzazione...\n"

);

if (pmm_init(

        magic,

        multiboot_info

    ) != 0)

{

serial_write_string(

        "Errore: PMM non inizializzato\n"

    );

kernel_halt();

}

boot_log_ok(

    "PMM"

);

#if BITEOS_SELFTEST
test_log_ok(

    "PMM self-test"

);
#endif


pmm_dump_stats();

/*

 * ========================================================

 * VMM

 * ========================================================

 */

serial_write_string(

    "VMM inizializzazione...\n"

);

if (vmm_init() != 0)

{

serial_write_string(

        "Errore: VMM non inizializzato\n"

    );

kernel_halt();

}

boot_log_ok(

    "VMM"

);

#if BITEOS_SELFTEST
test_log_ok(

    "VMM self-test"

);
#endif


/*

 * ========================================================

 * Local APIC MMIO

 * ========================================================

 *

 * The LAPIC physical register space is now mapped into the

 * kernel virtual address space.

 *

 * The mapping is also shared with existing address spaces.

 */

if (apic_mmio_init() != 0)

{

serial_write_string(

        "[APIC] MMIO initialization FAILED\n"

    );

kernel_halt();

}

biteos_selftest_check(apic_mmio_self_test(), "[APIC] MMIO self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Local APIC MMIO"

);
#endif



/*

 * ========================================================

 * CPU Manager

 * ========================================================

 *

 * Initialize the CPU topology before AP startup.

 *

 * CPU Manager uses the ACPI/MADT topology already discovered

 * above and creates the logical CPU descriptors:

 *

 *     CPU0 = BSP / ONLINE

 *     CPU1..N = AP / OFFLINE

 *

 * This must happen before smp_init(), because the AP entry path

 * resolves its logical CPU descriptor from its Local APIC ID.

 *

 * The APs are still not scheduler-active at this stage.

 */

cpu_init();

boot_log_ok(

    "CPU Manager"

);

biteos_selftest_check(cpu_self_test(), "CPU: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "CPU self-test"

);
#endif



/*

 * ========================================================

 * Local APIC Timer

 * ========================================================

 *

 * The LAPIC timer uses vector 48.

 *

 * The LAPIC timer is the per-CPU scheduler clock.

 *

 * The LAPIC timer is configured and register-tested here,

 * then started explicitly after STI for IRQ-path validation.

 */

biteos_selftest_check(apic_timer_self_test(), "[LAPIC-TIMER] self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "LAPIC Timer"

);
#endif



/*

 * ========================================================

 * Address Space

 * ========================================================

 */

serial_write_string(

    "Address Space inizializzazione...\n"

);

if (address_space_init() != 0)

{

serial_write_string(

        "Errore: Address Space non inizializzato\n"

    );

kernel_halt();

}

boot_log_ok(

    "Address Space"

);

#if BITEOS_SELFTEST
test_log_ok(

    "Address-space isolation"

);
#endif


#if BITEOS_SELFTEST
test_log_ok(

    "Address-space teardown"

);
#endif


#if BITEOS_SELFTEST
test_log_ok(

    "Address-space atomicity"

);
#endif


#if BITEOS_SELFTEST
test_log_ok(

    "Address-space topology"

);
#endif


#if BITEOS_SELFTEST
test_log_ok(

    "Address-space fault handling"

);
#endif

#if BITEOS_SELFTEST
test_log_ok(

    "Address-space lifecycle stress"

);
#endif


/*

 * ========================================================

 * Heap

 * ========================================================

 */

serial_write_string(

    "Heap inizializzazione...\n"

);

if (heap_init() != 0)

{

serial_write_string(

        "Errore: Heap non inizializzato\n"

    );

kernel_halt();

}

boot_log_ok(

    "Heap"

);

#if BITEOS_SELFTEST
test_log_ok(

    "Heap self-test"

);
#endif


/*

 * ========================================================

 * Kernel Stack Manager

 * ========================================================

 */

if (kstack_init() != 0)
{

serial_write_string(

        "KSTACK: initialization FAILED\n"

    );

kernel_halt();

}

boot_log_ok(

    "Kernel Stack"

);

biteos_selftest_check(kstack_self_test(), "KSTACK: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Kernel-stack self-test"

);
#endif


/*

 * ========================================================

 * Process Manager

 * ========================================================

 */

process_init();

boot_log_ok(

    "Process"

);

biteos_selftest_check(process_self_test(), "PROCESS: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Process self-test"

);
#endif



/*

 * ========================================================

 * Thread Manager

 * ========================================================

 */

thread_init();

boot_log_ok(

    "Thread"

);

biteos_selftest_check(thread_self_test(), "THREAD: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Thread self-test"

);
#endif



/*

 * ========================================================

 * CPU Idle Thread

 * ========================================================

 *

 * Create the dedicated idle thread after the Process

 * and Thread Managers are ready, but before the scheduler

 * starts using CPU-local scheduling state.

 *

 * The idle thread is pinned to CPU0 and is NOT inserted

 * into the normal runqueue.

 */

if (cpu_create_idle_thread() != 0)

{

serial_write_string(

        "CPU: idle thread creation FAILED\n"

    );

kernel_halt();

}

boot_log_ok(

    "CPU Idle"

);

/*

 * ========================================================

 * SMP / INIT-SIPI-SIPI

 * ========================================================

 *

 * The BSP Local APIC is ready, the LAPIC MMIO mapping is active,

 * and the CPU Manager already knows the ACPI/MADT CPU topology.

 *

 * smp_init() starts the first offline AP with:

 *

 *     INIT -> SIPI -> SIPI

 *

 * The AP trampoline enters long mode and ap_entry() initializes

 * the AP-local TSS, GDT, IDT and Local APIC state.

 *

 * Scheduler participation is intentionally deferred.

 */

if (smp_init() != 0)

{

serial_write_string(

        "[SMP] initialization FAILED\n"

    );

kernel_halt();

}

boot_log_ok(

    "SMP"

);

/*

 * ========================================================

 * SMP scheduler activation

 * ========================================================

 *

 * CPU1 waits in ap_entry() until the BSP publishes that

 * the scheduler workload is ready.

 */

/*

 * ========================================================

 * CPU Context

 * ========================================================

 */

biteos_selftest_check(context_self_test(), "CONTEXT: SELF-TEST FAILED\n");

boot_log_ok(

    "Context"

);


#if BITEOS_SELFTEST
test_log_ok(

    "Context self-test"

);
#endif



/*
 * ========================================================
 * User Space Foundations
 * ========================================================
 */

biteos_selftest_check(user_space_self_test(), "USER_SPACE: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "User space self-test"

);
#endif



biteos_selftest_check(userspace_boot_test(), "USER_SPACE: BOOT TEST FAILED\n");


/*
 * ========================================================
 * IPC Subsystem
 * ========================================================
 */

ipc_init();

biteos_selftest_check(ipc_self_test(), "IPC: SELF-TEST FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "IPC self-test"

);
#endif




/*

 * ========================================================

 * Scheduler

 * ========================================================

 */

scheduler_init();

/*
 * ========================================================
 * Scheduler CPU affinity self-test
 * ========================================================
 */

biteos_selftest_check(scheduler_affinity_self_test(), "SCHED-AFFINITY: self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Scheduler CPU affinity"

);
#endif



/*
 * ========================================================
 * Scheduler thread migration
 * ========================================================
 */

biteos_selftest_check(scheduler_migration_self_test(), "SCHED-MIGRATION: self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Scheduler thread migration"

);
#endif



/*
 * ========================================================
 * Scheduler migration stress
 * ========================================================
 */

biteos_selftest_check(scheduler_migration_stress_self_test(), "SCHED-MIGRATION-STRESS: self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Scheduler migration stress"

);
#endif

biteos_selftest_check(scheduler_multi_queue_smp_stress_self_test(), "SCHED-SMP-STRESS: self-test FAILED\n");

#if BITEOS_SELFTEST
test_log_ok(

    "Multi-queue SMP migration and remote wakeups"

);
#endif



/*
 * ========================================================

 * Scheduler test threads

 * ========================================================

 */

biteos_selftest_check(scheduler_self_test_setup(), "SCHED: setup FAILED\n");


boot_log_ok(

    "Scheduler"

);

/*

 * ========================================================

 * Scheduler benchmark

 * ========================================================

 */

#if BITEOS_SELFTEST
serial_write_string(

    "\n"

    "========================================\n"

    "[BENCH] Starting scheduler tests\n"

    "========================================\n"

);

biteos_selftest_check(scheduler_benchmark_run(), "[BENCH] Scheduler benchmark FAILED\n");


serial_write_string(

    "\n"

    "[BENCH] Scheduler benchmark COMPLETE\n"

);
#endif


/*

 * ========================================================

 * PIC

 * ========================================================

 */

pic_remap();

boot_log_ok(

    "PIC"

);

/*

 * ========================================================

 * Timer

 * ========================================================

 */

boot_log_ok(

    "Timer"

);

/*

 * ========================================================

 * Keyboard

 * ========================================================

 */

keyboard_init();

boot_log_ok(

    "Keyboard"

);

/*

 * ========================================================

 * BITEOS Dashboard

 * ========================================================

 */

biteos_dashboard_init();

/*

 * ========================================================

 * Timer / Keyboard preparation

 * ========================================================

 *

 * IRQ0 (PIT) and IRQ1 (keyboard) remain masked while the

 * LAPIC Timer IRQ path is being validated.

 *

 * kernel_main is not a scheduled thread. If IRQ0 is enabled

 * before this validation, the first PIT scheduler tick may

 * switch context away from kernel_main permanently.

 */

serial_write_string(

    "Timer e tastiera pronti\n"

);

serial_write_string(

    "LAPIC Timer pronto (vector 48)\n"

);

/*

 * ========================================================

 * Enable CPU interrupts

 * ========================================================

 *

 * STI enables CPU interrupt recognition, while PIC IRQ0/IRQ1

 * are still masked.

 *

 * The LAPIC Timer can therefore validate vector 48 without

 * the PIT scheduler taking control first.

 */

__asm__ __volatile__(

    "sti"

);

cpu_enable_tlb_ipi();

#if BITEOS_SELFTEST
/*

 * ========================================================

 * Start LAPIC Timer

 * ========================================================

 *

 * The register self-test leaves the timer stopped.

 *

 * Start it after STI to validate real vector 48 delivery.

 */

apic_timer_start(

    LAPIC_TIMER_TEST_COUNT

);

/*

 * ========================================================

 * LAPIC Timer IRQ validation

 * ========================================================

 *

 * LAPIC Timer

 *      ->

 * IDT vector 48

 *      ->

 * lapic_timer_irq

 *      ->

 * lapic_timer_handler

 *      ->

 * lapic_ticks++

 *      ->

 * APIC EOI

 */

if (lapic_timer_irq_self_test() != 0)

{

serial_write_string(

        "[TEST] LAPIC Timer IRQ 48 ........ FAILED\n"

    );

apic_timer_stop();

kernel_halt();

}

/*

 * ========================================================

 * IRQ validation successful

 * ========================================================

 */

test_log_ok(

    "LAPIC Timer IRQ 48"

);

/*

 * ========================================================

 * Stop test timer

 * ========================================================

 */

apic_timer_stop();
#endif /* BITEOS_SELFTEST */


/*

 * ========================================================

 * Start BSP LAPIC scheduler timer

 * ========================================================

 *

 * The LAPIC timer is the per-CPU scheduler clock.

 *

 * CPU1 starts its own local timer after scheduler_ready.

 *

 * PIT IRQ0 is not used as the scheduler clock anymore.

 *

 */
apic_timer_start(
    LAPIC_TIMER_TEST_COUNT
);

/*
 * ========================================================
 * Real Ring 3 IPC Rendezvous Test Setup
 * ========================================================
 */
biteos_selftest_check(ipc_rendezvous_real_setup(), "[IPC-RENDEZVOUS] setup FAILED\n");


smp_scheduler_set_ready();
/*
 * Cross-CPU TLB shootdown regression seed (self-test).
 * Requires CPU1 STI + accepts_tlb_ipi; runs after the gate opens.
 */
tlbseed_bsp_run();


serial_write_string(
    "[SMP] scheduler ready -> CPU1 may start\n"
);

/*
 * Enable Keyboard IRQ

 * ========================================================

 *

 * IRQ1 = Keyboard.

 */

pic_clear_mask(

    1

);

/*

 * ========================================================

 * Initial dashboard update

 * ========================================================

 */

biteos_dashboard_update();

/*

 * ========================================================

 * Kernel idle

 * ========================================================

 */

for (;;)

{

    __asm__ __volatile__(

        "hlt"

    );

}

}
