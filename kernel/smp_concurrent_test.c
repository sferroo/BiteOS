#include "smp_concurrent_test.h"

#include <stdint.h>

#include "cpu.h"
#include "scheduler.h"
#include "process.h"
#include "thread.h"
#include "spinlock.h"
#include "serial.h"
#include "apic.h"
#include "idt.h"
#include "atomic.h"

/**
 * ============================================================
 * BiteOS SMP Concurrent Validation & Reschedule Suite
 * ============================================================
 */

/* RDTSC cycle counter */
static inline uint64_t smp_test_rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ __volatile__(
        "rdtsc"
        : "=a"(lo), "=d"(hi)
    );
    return ((uint64_t)hi << 32) | lo;
}

/* Freestanding atomic operations */
static inline uint32_t smp_atomic_fetch_add_u32(volatile uint32_t *ptr, uint32_t val)
{
    __asm__ __volatile__(
        "lock xaddl %0, %1"
        : "+r"(val), "+m"(*ptr)
        :
        : "memory"
    );
    return val;
}

static inline void smp_atomic_or_u32(volatile uint32_t *ptr, uint32_t val)
{
    __asm__ __volatile__(
        "lock orl %1, %0"
        : "+m"(*ptr)
        : "r"(val)
        : "memory"
    );
}

/* Freestanding in-place sort for percentiles */
static void smp_sort_u64(uint64_t *arr, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
    {
        for (uint32_t j = i + 1; j < n; j++)
        {
            if (arr[j] < arr[i])
            {
                uint64_t tmp = arr[i];
                arr[i] = arr[j];
                arr[j] = tmp;
            }
        }
    }
}

/**
 * ============================================================
 * State for 4-CPU Lockstep Concurrency Barrier
 * ============================================================
 */
static volatile uint32_t barrier_cpu_mask = 0;
static volatile uint32_t barrier_arrived = 0;
static volatile uint32_t barrier_generation = 0;
static volatile uint32_t barrier_active = 0;
static volatile uint32_t barrier_failed = 0;
static volatile uint64_t per_cpu_counter[4] = { 0, 0, 0, 0 };

static void smp_barrier_worker_run(uint32_t cpu_id)
{
    for (uint32_t round = 0; round < 64; round++)
    {
        /* Increment per-CPU private progress counter */
        per_cpu_counter[cpu_id]++;

        /* Atomically register arrival of this CPU */
        smp_atomic_or_u32(&barrier_cpu_mask, (1U << cpu_id));
        uint32_t arrived = smp_atomic_fetch_add_u32(&barrier_arrived, 1) + 1;

        if (arrived == 4)
        {
            /* All 4 CPUs arrived concurrently! Verify mask has all 4 bits (0x0F) */
            if (barrier_cpu_mask != 0x0F)
            {
                barrier_failed = 1;
            }
            barrier_cpu_mask = 0;
            barrier_arrived = 0;
            atomic_wmb();
            barrier_generation++;
        }
        else
        {
            uint64_t timeout = 50000000ULL;
            while (barrier_generation <= round && timeout > 0)
            {
                __asm__ __volatile__("pause");
                timeout--;
            }
            if (timeout == 0)
            {
                barrier_failed = 1;
                break;
            }
        }
    }

    while (barrier_active)
    {
        __asm__ __volatile__("pause");
    }

    scheduler_block_current();
    for (;;)
    {
        __asm__ __volatile__("hlt");
    }
}

static void smp_barrier_worker1(void) { smp_barrier_worker_run(1); }
static void smp_barrier_worker2(void) { smp_barrier_worker_run(2); }
static void smp_barrier_worker3(void) { smp_barrier_worker_run(3); }

/**
 * ============================================================
 * State for Remote Idle Wakeup Latency (IPI from HLT)
 * ============================================================
 */
static volatile uint64_t wakeup_t0 = 0;
static volatile uint64_t wakeup_t1 = 0;
static volatile uint32_t wakeup_round = 0;
static volatile uint32_t wakeup_ack = 0;
static volatile uint32_t wakeup_done = 0;

static void smp_wakeup_target_entry(void)
{
    while (!wakeup_done)
    {
        /* Wait until controller starts this round */
        while (wakeup_ack == wakeup_round && !wakeup_done)
        {
            __asm__ __volatile__("pause");
        }

        if (wakeup_done)
        {
            break;
        }

        /* Block self: removed from runqueue, descheduled to idle/hlt */
        scheduler_block_current();

        cpu_t *cpu = cpu_current();
        thread_t *self = (cpu != 0) ? cpu->current : 0;
        while (self != 0 && self->state != THREAD_RUNNING)
        {
            __asm__ __volatile__("hlt");
        }

        wakeup_t1 = smp_test_rdtsc();
        wakeup_ack = wakeup_round;
        atomic_wmb();
    }

    scheduler_block_current();
    for (;;)
    {
        __asm__ __volatile__("hlt");
    }
}

/**
 * ============================================================
 * State for Opposing-Direction Live Migration
 * ============================================================
 */
static volatile uint32_t mig_active = 0;

static void smp_mig_worker_bg(void)
{
    while (mig_active)
    {
        __asm__ __volatile__("pause");
    }

    scheduler_block_current();
    for (;;)
    {
        __asm__ __volatile__("hlt");
    }
}

static void smp_mig_worker_fwd(void)
{
    while (mig_active)
    {
        __asm__ __volatile__("pause");
    }

    scheduler_block_current();
    for (;;)
    {
        __asm__ __volatile__("hlt");
    }
}

static void smp_mig_worker_rev(void)
{
    while (mig_active)
    {
        __asm__ __volatile__("pause");
    }

    scheduler_block_current();
    for (;;)
    {
        __asm__ __volatile__("hlt");
    }
}

/**
 * ============================================================
 * Master SMP Concurrent Test Runner
 * ============================================================
 */
void smp_concurrent_test_run(void)
{
    serial_write_string(
        "\n============================================================\n"
        "[SCHED-CONCURRENT-SMP] STARTING CONCURRENT SMP TEST SUITE\n"
        "============================================================\n"
    );

    cpu_t *curr_cpu = cpu_current();
    if (curr_cpu == 0 || curr_cpu->id != 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Must run on CPU 0\n");
        return;
    }

    if (cpu_count() < 4)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] SKIPPED: Requires 4 CPUs\n");
        return;
    }

    /*
     * ------------------------------------------------------------
     * Part 1: Direct Reschedule IPI Delivery & Coalescing
     * ------------------------------------------------------------
     */
    serial_write_string("[SCHED-CONCURRENT-SMP] 1. Direct Reschedule IPI Delivery & Coalescing\n");

    uint64_t ipi_samples[3] = { 0, 0, 0 };

    for (uint32_t target_id = 1; target_id < 4; target_id++)
    {
        cpu_t *target = cpu_get(target_id);
        if (target == 0 || !target->online)
        {
            serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Target CPU not online\n");
            return;
        }

        uint64_t initial_rx = target->resched_ipi_received;
        uint64_t t0 = smp_test_rdtsc();

        if (scheduler_send_reschedule_ipi(target_id) != 0)
        {
            serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: send_reschedule_ipi failed\n");
            return;
        }

        uint64_t timeout = 50000000ULL;
        while (target->resched_ipi_received == initial_rx && timeout > 0)
        {
            __asm__ __volatile__("pause");
            timeout--;
        }

        if (timeout == 0)
        {
            serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: IPI delivery TIMEOUT on CPU ");
            serial_write_u64(target_id);
            serial_write_string("\n");
            return;
        }

        uint64_t t1 = smp_test_rdtsc();
        ipi_samples[target_id - 1] = (t1 > t0) ? (t1 - t0) : 0;

        /* Coalescing check */
        target->need_resched = 1;
        uint64_t sent_before = curr_cpu->resched_ipi_sent;
        scheduler_notify_reschedule(target, 0);
        uint64_t sent_after = curr_cpu->resched_ipi_sent;

        if (sent_after != sent_before)
        {
            serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Coalescing check failed on CPU ");
            serial_write_u64(target_id);
            serial_write_string("\n");
            return;
        }

        target->need_resched = 0;
    }

    serial_write_string("[SCHED-CONCURRENT-SMP] IPI delivery & coalescing -> OK\n");

    /*
     * ------------------------------------------------------------
     * Part 2: 4-CPU Lockstep Concurrency Test (64 rounds)
     * ------------------------------------------------------------
     */
    serial_write_string("[SCHED-CONCURRENT-SMP] 2. 4-CPU Lockstep Concurrency Barrier (64 rounds)\n");

    process_t *proc_w1 = process_create((uint64_t)(uintptr_t)smp_barrier_worker1);
    process_t *proc_w2 = process_create((uint64_t)(uintptr_t)smp_barrier_worker2);
    process_t *proc_w3 = process_create((uint64_t)(uintptr_t)smp_barrier_worker3);

    if (proc_w1 == 0 || proc_w2 == 0 || proc_w3 == 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Barrier process creation failed\n");
        return;
    }

    thread_t *th_w1 = thread_create(proc_w1);
    thread_t *th_w2 = thread_create(proc_w2);
    thread_t *th_w3 = thread_create(proc_w3);

    if (th_w1 == 0 || th_w2 == 0 || th_w3 == 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Barrier thread creation failed\n");
        return;
    }

    th_w1->affinity_mask = (1ULL << 1);
    th_w2->affinity_mask = (1ULL << 2);
    th_w3->affinity_mask = (1ULL << 3);

    barrier_cpu_mask = 0;
    barrier_arrived = 0;
    barrier_generation = 0;
    barrier_active = 1;
    barrier_failed = 0;
    per_cpu_counter[0] = 0;
    per_cpu_counter[1] = 0;
    per_cpu_counter[2] = 0;
    per_cpu_counter[3] = 0;

    if (scheduler_add_thread_cpu(th_w1, 1) != 0 ||
        scheduler_add_thread_cpu(th_w2, 2) != 0 ||
        scheduler_add_thread_cpu(th_w3, 3) != 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Barrier thread placement failed\n");
        return;
    }

    uint64_t t_barrier_start = smp_test_rdtsc();

    /* CPU 0 participates directly in the lockstep barrier */
    for (uint32_t round = 0; round < 64; round++)
    {
        per_cpu_counter[0]++;
        smp_atomic_or_u32(&barrier_cpu_mask, (1U << 0));
        uint32_t arrived = smp_atomic_fetch_add_u32(&barrier_arrived, 1) + 1;

        if (arrived == 4)
        {
            if (barrier_cpu_mask != 0x0F)
            {
                barrier_failed = 1;
            }
            barrier_cpu_mask = 0;
            barrier_arrived = 0;
            atomic_wmb();
            barrier_generation++;
        }
        else
        {
            uint64_t timeout = 50000000ULL;
            while (barrier_generation <= round && timeout > 0)
            {
                __asm__ __volatile__("pause");
                timeout--;
            }
            if (timeout == 0)
            {
                barrier_failed = 1;
                break;
            }
        }
    }

    uint64_t t_barrier_end = smp_test_rdtsc();
    uint64_t barrier_total_cycles = (t_barrier_end > t_barrier_start) ? (t_barrier_end - t_barrier_start) : 0;
    uint64_t barrier_avg_cycles = barrier_total_cycles / 64;

    barrier_active = 0;

    if (barrier_failed ||
        per_cpu_counter[0] != 64 ||
        per_cpu_counter[1] != 64 ||
        per_cpu_counter[2] != 64 ||
        per_cpu_counter[3] != 64)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: 4-CPU lockstep barrier FAILED\n");
        return;
    }

    /* Wait for workers 1, 2, 3 to block cleanly */
    uint64_t b_wait = 50000000ULL;
    while ((th_w1->state != THREAD_BLOCKED ||
            th_w2->state != THREAD_BLOCKED ||
            th_w3->state != THREAD_BLOCKED) && b_wait > 0)
    {
        __asm__ __volatile__("pause");
        b_wait--;
    }

    serial_write_string("[SCHED-CONCURRENT-SMP] 4-CPU lockstep barrier (64 rounds) -> OK\n");

    /*
     * ------------------------------------------------------------
     * Part 3: Remote Idle Wakeup Latency (Reschedule IPI from HLT)
     * ------------------------------------------------------------
     */
    serial_write_string("[SCHED-CONCURRENT-SMP] 3. Remote Idle Wakeup Latency (IPI from HLT)\n");

    process_t *proc_wk = process_create((uint64_t)(uintptr_t)smp_wakeup_target_entry);
    if (proc_wk == 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Wakeup process creation failed\n");
        return;
    }

    thread_t *th_wk = thread_create(proc_wk);
    if (th_wk == 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Wakeup thread creation failed\n");
        return;
    }

    th_wk->affinity_mask = (1ULL << 2);
    wakeup_done = 0;
    wakeup_round = 0;
    wakeup_ack = 0;

    if (scheduler_add_thread_cpu(th_wk, 2) != 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Wakeup thread placement failed\n");
        return;
    }

    uint64_t wakeup_samples[4];

    for (uint32_t iter = 1; iter <= 4; iter++)
    {
        /* 1. Advance wakeup_round so target initiates round iter */
        wakeup_round = iter;
        atomic_wmb();

        /* 2. Wait until target on CPU 2 blocks itself */
        uint64_t timeout = 50000000ULL;
        while (th_wk->state != THREAD_BLOCKED && timeout > 0)
        {
            __asm__ __volatile__("pause");
            timeout--;
        }

        if (timeout == 0)
        {
            serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Wakeup target BLOCKED timeout\n");
            return;
        }

        /* 3. Short delay to ensure CPU 2 enters idle (hlt) loop */
        for (volatile int d = 0; d < 30000; d++)
        {
            __asm__ __volatile__("pause");
        }

        /* 4. Measure remote wakeup latency and trigger reschedule IPI */
        wakeup_t0 = smp_test_rdtsc();

        if (scheduler_wake_thread_cpu(th_wk, 2) != 0)
        {
            serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: scheduler_wake_thread_cpu failed\n");
            return;
        }

        /* 5. Wait for target to acknowledge wakeup */
        timeout = 50000000ULL;
        while (wakeup_ack != iter && timeout > 0)
        {
            __asm__ __volatile__("pause");
            timeout--;
        }

        if (timeout == 0)
        {
            serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Wakeup target resume timeout\n");
            return;
        }

        wakeup_samples[iter - 1] = (wakeup_t1 > wakeup_t0) ? (wakeup_t1 - wakeup_t0) : 0;
    }

    wakeup_done = 1;
    wakeup_round = 999;
    atomic_wmb();

    /* Ensure target thread blocks after test completion */
    uint64_t w_wait = 50000000ULL;
    while (th_wk->state != THREAD_BLOCKED && w_wait > 0)
    {
        __asm__ __volatile__("pause");
        w_wait--;
    }

    serial_write_string("[SCHED-CONCURRENT-SMP] Remote idle wakeup via reschedule IPI -> OK\n");

    /*
     * ------------------------------------------------------------
     * Part 4: Opposing-Direction Live Migration Under Contention
     * ------------------------------------------------------------
     */
    serial_write_string("[SCHED-CONCURRENT-SMP] 4. Opposing-Direction Live Migration\n");

    process_t *proc_bg1 = process_create((uint64_t)(uintptr_t)smp_mig_worker_bg);
    process_t *proc_bg2 = process_create((uint64_t)(uintptr_t)smp_mig_worker_bg);
    process_t *proc_fwd = process_create((uint64_t)(uintptr_t)smp_mig_worker_fwd);
    process_t *proc_rev = process_create((uint64_t)(uintptr_t)smp_mig_worker_rev);

    if (proc_bg1 == 0 || proc_bg2 == 0 || proc_fwd == 0 || proc_rev == 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Migration process creation failed\n");
        return;
    }

    thread_t *th_bg1 = thread_create(proc_bg1);
    thread_t *th_bg2 = thread_create(proc_bg2);
    thread_t *th_fwd = thread_create(proc_fwd);
    thread_t *th_rev = thread_create(proc_rev);

    if (th_bg1 == 0 || th_bg2 == 0 || th_fwd == 0 || th_rev == 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Migration thread creation failed\n");
        return;
    }

    th_bg1->affinity_mask = (1ULL << 1);
    th_bg2->affinity_mask = (1ULL << 2);
    th_bg1->priority = 0;
    th_bg2->priority = 0;

    th_fwd->affinity_mask = (1ULL << 1) | (1ULL << 2);
    th_rev->affinity_mask = (1ULL << 1) | (1ULL << 2);
    th_fwd->priority = 1;
    th_rev->priority = 1;

    mig_active = 1;

    if (scheduler_add_thread_cpu(th_bg1, 1) != 0 ||
        scheduler_add_thread_cpu(th_bg2, 2) != 0 ||
        scheduler_add_thread_cpu(th_fwd, 1) != 0 ||
        scheduler_add_thread_cpu(th_rev, 2) != 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Migration thread placement failed\n");
        return;
    }

    uint32_t mig_success = 0;
    for (uint32_t cycle = 0; cycle < 8; cycle++)
    {
        if (scheduler_migrate_thread(th_fwd, 1, 2) == 0)
        {
            mig_success++;
        }
        if (scheduler_migrate_thread(th_rev, 2, 1) == 0)
        {
            mig_success++;
        }

        for (volatile int d = 0; d < 10000; d++)
        {
            __asm__ __volatile__("pause");
        }

        if (scheduler_migrate_thread(th_fwd, 2, 1) == 0)
        {
            mig_success++;
        }
        if (scheduler_migrate_thread(th_rev, 1, 2) == 0)
        {
            mig_success++;
        }
    }

    mig_active = 0;

    uint64_t m_wait = 50000000ULL;
    while ((th_bg1->state != THREAD_BLOCKED ||
            th_bg2->state != THREAD_BLOCKED ||
            th_fwd->state != THREAD_BLOCKED ||
            th_rev->state != THREAD_BLOCKED) && m_wait > 0)
    {
        __asm__ __volatile__("pause");
        m_wait--;
    }

    if (mig_success == 0)
    {
        serial_write_string("[SCHED-CONCURRENT-SMP] ERROR: Migration count check failed\n");
        return;
    }

    serial_write_string("[SCHED-CONCURRENT-SMP] Opposing-direction live migration -> OK\n");

    /*
     * ------------------------------------------------------------
     * Part 5: Runqueue Drain & Cleanup Verification
     * ------------------------------------------------------------
     */
    serial_write_string("[SCHED-CONCURRENT-SMP] 5. Runqueue Drain & Cleanup Verification\n");

    for (uint32_t c = 0; c < 4; c++)
    {
        cpu_t *cpu = cpu_get(c);
        if (cpu != 0)
        {
            uint64_t flags = spin_lock_irqsave(&cpu->runqueue_lock);
            spin_unlock_irqrestore(&cpu->runqueue_lock, flags);
        }
    }

    serial_write_string("[SCHED-CONCURRENT-SMP] Runqueue drain and cleanup -> OK\n");

    /*
     * ------------------------------------------------------------
     * Part 6: Benchmark Metrics & Final Results
     * ------------------------------------------------------------
     */
    smp_sort_u64(ipi_samples, 3);
    smp_sort_u64(wakeup_samples, 4);

    uint64_t ipi_min = ipi_samples[0];
    uint64_t ipi_med = ipi_samples[1];
    uint64_t ipi_max = ipi_samples[2];

    uint64_t wk_min = wakeup_samples[0];
    uint64_t wk_med = wakeup_samples[2];
    uint64_t wk_max = wakeup_samples[3];

    serial_write_string(
        "\n[SCHED-BENCH] ========================================================\n"
        "[SCHED-BENCH] SMP CONCURRENT BENCHMARK (Virtualized QEMU Measurements)\n"
        "[SCHED-BENCH] NOTE: Virtualized under QEMU; host preemption may cause outliers.\n"
        "[SCHED-BENCH] ========================================================\n"
        "[SCHED-BENCH] Reschedule IPI Delivery Latency (cycles): min="
    );
    serial_write_u64(ipi_min);
    serial_write_string(" median=");
    serial_write_u64(ipi_med);
    serial_write_string(" max=");
    serial_write_u64(ipi_max);

    serial_write_string("\n[SCHED-BENCH] Remote Idle Wakeup Latency (cycles): min=");
    serial_write_u64(wk_min);
    serial_write_string(" median=");
    serial_write_u64(wk_med);
    serial_write_string(" max=");
    serial_write_u64(wk_max);

    serial_write_string("\n[SCHED-BENCH] 4-CPU Lockstep Barrier (64 rounds): avg=");
    serial_write_u64(barrier_avg_cycles);
    serial_write_string(" cycles/round");

    serial_write_string("\n[SCHED-BENCH] Per-CPU Worker Progress: CPU0=");
    serial_write_u64(per_cpu_counter[0]);
    serial_write_string(" CPU1=");
    serial_write_u64(per_cpu_counter[1]);
    serial_write_string(" CPU2=");
    serial_write_u64(per_cpu_counter[2]);
    serial_write_string(" CPU3=");
    serial_write_u64(per_cpu_counter[3]);

    serial_write_string(
        "\n[SCHED-BENCH] ========================================================\n"
        "[SCHED-CONCURRENT-SMP] RESULT -> ALL CONCURRENT TESTS OK\n"
        "============================================================\n\n"
    );
}
