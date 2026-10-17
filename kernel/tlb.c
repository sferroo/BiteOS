#include "tlb.h"

#include <stdint.h>

#include "apic.h"
#include "atomic.h"
#include "cpu.h"
#include "idt.h"
#include "panic.h"
#include "serial.h"
#include "spinlock.h"
#include "biteos_config.h"
#include "tlbseed.h"


/*
 * ============================================================
 * TLB shootdown state
 * ============================================================
 *
 * Single-flight: only one shootdown runs at a time.
 *
 * Remote targets are limited to CPUs with accepts_tlb_ipi
 * (set after that CPU's STI). Fixed IPIs to CLI APs cannot
 * be ACKed and must not be sent.
 *
 * The busy flag is claimed without altering the caller's IF.
 * Contending CPUs (even with IF=0) service any active shootdown
 * targeting them via tlb_shootdown_ack_self() to prevent deadlock.
 *
 * A monotonically increasing generation counter and atomic
 * target bitmask prevent stale/delayed IPI attribution and
 * counter underflow across successive shootdowns.
 *
 * The IPI handler never takes locks.
 *
 * Closes 5fa6a55: remote INVLPG after shared higher-half PTE
 * invalidation.
 * ============================================================
 */

static atomic_u64_t tlb_shootdown_busy =
{
    .value = 0ULL
};

static volatile uint64_t tlb_shootdown_va = 0;

static atomic_u64_t tlb_shootdown_generation =
{
    .value = 0ULL
};

static atomic_u64_t tlb_target_mask =
{
    .value = 0ULL
};

static atomic_u64_t tlb_shootdown_pending =
{
    .value = 0ULL
};

static atomic_u64_t tlb_cpu_ack_generation[CPU_MAX];


/*
 * ============================================================
 * Local INVLPG
 * ============================================================
 */

static void tlb_invlpg_local(
    uint64_t virtual_address
)
{
    __asm__ __volatile__(
        "invlpg (%0)"
        :
        : "r"(virtual_address)
        : "memory"
    );
}


/*
 * ============================================================
 * RFLAGS helpers
 * ============================================================
 */

static uint64_t tlb_read_rflags(void)
{
    uint64_t flags;

    __asm__ __volatile__(
        "pushfq\n"
        "popq %0"
        : "=r"(flags)
        :
        : "memory"
    );

    return flags;
}


static void tlb_write_rflags(
    uint64_t flags
)
{
    __asm__ __volatile__(
        "pushq %0\n"
        "popfq"
        :
        : "r"(flags)
        : "memory",
          "cc"
    );
}


/*
 * ============================================================
 * Target selection
 * ============================================================
 *
 * Only online CPUs that have published accepts_tlb_ipi.
 */

static uint64_t tlb_count_targets(
    const cpu_t *self
)
{
    uint64_t target_count = 0;
    uint64_t i;

    for (i = 0; i < CPU_MAX; ++i)
    {
        cpu_t *cpu =
            cpu_get(i);

        if (cpu == 0)
            continue;

        if (!cpu->online)
            continue;

        if (!cpu->accepts_tlb_ipi)
            continue;

        if (self != 0 &&
            cpu->id == self->id)
        {
            continue;
        }

        ++target_count;
    }

    return target_count;
}


/*
 * ============================================================
 * Contention self-service hook
 * ============================================================
 *
 * Called while spinning on tlb_shootdown_busy to service any
 * outstanding shootdown targeting this CPU. Breaks deadlock
 * when caller has IF=0 and cannot take Fixed IPIs.
 */

static void tlb_shootdown_ack_self(
    const cpu_t *self
)
{
    if (self == 0 || self->id >= CPU_MAX)
    {
        return;
    }

    uint64_t cpu_bit = (1ULL << self->id);

    if ((atomic_load_u64(&tlb_target_mask) & cpu_bit) == 0ULL)
    {
        return;
    }

    uint64_t gen = atomic_load_u64(&tlb_shootdown_generation);
    if (atomic_load_u64(&tlb_cpu_ack_generation[self->id]) >= gen)
    {
        return;
    }

    /*
     * Atomic claim: only the single execution context that
     * transitions our bit from 1 -> 0 performs invalidation
     * and decrements pending.
     */
    uint64_t prev =
        atomic_fetch_and_u64(
            &tlb_target_mask,
            ~cpu_bit
        );

    if ((prev & cpu_bit) != 0ULL)
    {
        atomic_rmb();

        uint64_t virtual_address =
            tlb_shootdown_va;

        tlb_invlpg_local(
            virtual_address
        );

#if BITEOS_SELFTEST
        if (self->id < 64ULL)
        {
            tlbseed_ipi_rx[self->id]++;
        }
#endif

        atomic_store_u64(
            &tlb_cpu_ack_generation[self->id],
            gen
        );

        atomic_fetch_sub_u64(
            &tlb_shootdown_pending,
            1ULL
        );
    }
}


/*
 * ============================================================
 * IPI handler
 * ============================================================
 */

void tlb_shootdown_interrupt(
    cpu_context_t *frame
)
{
    (void)frame;

    cpu_t *self = cpu_current();

    if (self != 0 && self->id < CPU_MAX)
    {
        uint64_t cpu_bit = (1ULL << self->id);
        uint64_t gen = atomic_load_u64(&tlb_shootdown_generation);

        if ((atomic_load_u64(&tlb_target_mask) & cpu_bit) != 0ULL &&
            atomic_load_u64(&tlb_cpu_ack_generation[self->id]) < gen)
        {
            uint64_t prev =
                atomic_fetch_and_u64(
                    &tlb_target_mask,
                    ~cpu_bit
                );

            if ((prev & cpu_bit) != 0ULL)
            {
                atomic_rmb();

                uint64_t virtual_address =
                    tlb_shootdown_va;

                tlb_invlpg_local(
                    virtual_address
                );

#if BITEOS_SELFTEST
                if (self->id < 64ULL)
                {
                    tlbseed_ipi_rx[self->id]++;
                }
#endif

                atomic_store_u64(
                    &tlb_cpu_ack_generation[self->id],
                    gen
                );

                /*
                 * Publish ACK after INVLPG completes.
                 */
                atomic_fetch_sub_u64(
                    &tlb_shootdown_pending,
                    1ULL
                );
            }
        }
    }

    apic_eoi();
}


/*
 * ============================================================
 * Shootdown entry
 * ============================================================
 */

void tlb_shootdown_page(
    uint64_t virtual_address
)
{
    cpu_t *self;
    uint64_t target_count;
    uint64_t i;
    uint64_t saved_rflags;
    uint64_t wait_spins;

    /*
     * Always invalidate locally first.
     */
    tlb_invlpg_local(
        virtual_address
    );

    self = cpu_current();

    if (self == 0)
    {
        return;
    }

    /*
     * Remotes that still have CLI (pre-STI APs / early BSP)
     * cannot ACK Fixed IPIs. Skip remote shootdown until at
     * least one other CPU has published accepts_tlb_ipi.
     */
    target_count =
        tlb_count_targets(self);

    if (target_count == 0ULL)
    {
        return;
    }

    /*
     * --------------------------------------------------------
     * Preserve caller's interrupt state across the entire
     * operation (F-03).
     *
     * NEVER issue an unconditional "sti". If caller had IF=0,
     * interrupts remain disabled.
     * --------------------------------------------------------
     */
    saved_rflags =
        tlb_read_rflags();

    /*
     * Spin to claim single-flight shootdown busy lock.
     * While spinning, service any inbound shootdown requested
     * by the current lock holder so we do not deadlock if our
     * interrupts are disabled (F-03).
     */
    for (;;)
    {
        uint64_t previous =
            atomic_compare_exchange_u64(
                &tlb_shootdown_busy,
                0ULL,
                1ULL
            );

        if (previous == 0ULL)
        {
            break;
        }

        tlb_shootdown_ack_self(self);

        spinlock_pause();
    }

    /*
     * Exclusive owner: mask IRQs for target snapshot, send,
     * and ACK wait.
     */
    __asm__ __volatile__(
        "cli"
        :
        :
        : "memory"
    );

    /*
     * Snapshot target CPUs under exclusive ownership.
     */
    uint64_t target_mask = 0;
    target_count = 0;

    for (i = 0; i < CPU_MAX; ++i)
    {
        cpu_t *cpu =
            cpu_get(i);

        if (cpu == 0)
            continue;

        if (!cpu->online)
            continue;

        if (!cpu->accepts_tlb_ipi)
            continue;

        if (self != 0 &&
            cpu->id == self->id)
        {
            continue;
        }

        target_mask |= (1ULL << i);
        target_count++;
    }

    if (target_count == 0ULL)
    {
        atomic_store_u64(
            &tlb_shootdown_busy,
            0ULL
        );

        tlb_write_rflags(
            saved_rflags
        );

        return;
    }

    /*
     * --------------------------------------------------------
     * Publish generation, VA, pending count, and atomic target mask.
     *
     * Order:
     * 1. Increment generation
     * 2. Store virtual_address
     * 3. Store pending count
     * 4. Memory write barrier
     * 5. Store target_mask (announcement gateway)
     * 6. Full memory barrier
     * --------------------------------------------------------
     */
    atomic_fetch_add_u64(
        &tlb_shootdown_generation,
        1ULL
    );

    tlb_shootdown_va =
        virtual_address;

    atomic_store_u64(
        &tlb_shootdown_pending,
        target_count
    );

    atomic_wmb();

    atomic_store_u64(
        &tlb_target_mask,
        target_mask
    );

    atomic_mb();

    for (i = 0; i < CPU_MAX; ++i)
    {
        if ((target_mask & (1ULL << i)) == 0ULL)
        {
            continue;
        }

        cpu_t *cpu =
            cpu_get(i);

        if (cpu == 0)
            continue;

        if (apic_send_ipi(
                cpu->apic_id,
                (uint8_t)IDT_VECTOR_TLB_SHOOTDOWN
            ) != 0)
        {
            serial_write_string(
                "\n[TLB] FATAL: Fixed IPI send FAILED (APIC error) - halting\n"
            );
            panic("TLB shootdown IPI send failure");
        }
    }

    /*
     * --------------------------------------------------------
     * Wait for every remote ACK.
     *
     * FAIL-STOP on timeout (F-01): The sender must NEVER proceed
     * with page-table reclamation or physical memory reuse if a
     * remote CPU has not acknowledged the shootdown.
     * --------------------------------------------------------
     */
    wait_spins = 0;

    while (atomic_load_u64(
               &tlb_shootdown_pending
           ) != 0ULL)
    {
        spinlock_pause();
        ++wait_spins;

        if (wait_spins >= 100000000ULL)
        {
            serial_write_string(
                "\n[TLB] FATAL: shootdown ACK timeout (remote CPU hung)\n"
            );
            panic("TLB shootdown ACK timeout");
        }
    }

    atomic_mb();

    /*
     * Clear target mask before releasing busy lock.
     */
    atomic_store_u64(
        &tlb_target_mask,
        0ULL
    );

    atomic_mb();

    atomic_store_u64(
        &tlb_shootdown_busy,
        0ULL
    );

    tlb_write_rflags(
        saved_rflags
    );
}
