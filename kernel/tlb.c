#include "tlb.h"

#include <stdint.h>

#include "apic.h"
#include "atomic.h"
#include "cpu.h"
#include "idt.h"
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
 * The busy flag is claimed with interrupts enabled so a CPU
 * waiting to start a shootdown can still service an inbound
 * Fixed IPI and ACK another CPU's request.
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

static atomic_u64_t tlb_shootdown_pending =
{
    .value = 0ULL
};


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
 * IPI handler
 * ============================================================
 */

void tlb_shootdown_interrupt(
    cpu_context_t *frame
)
{
    (void)frame;

#if BITEOS_SELFTEST
    {
        cpu_t *self = cpu_current();
        if (self != 0 && self->id < 64ULL)
        {
            tlbseed_ipi_rx[self->id]++;
        }
    }
#endif

    uint64_t virtual_address =
        tlb_shootdown_va;

    tlb_invlpg_local(
        virtual_address
    );

    /*
     * Publish ACK after INVLPG completes.
     */
    atomic_fetch_sub_u64(
        &tlb_shootdown_pending,
        1ULL
    );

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
     * Claim single-flight with IRQs enabled.
     *
     * Safe here: we only reach this path when remote CPUs
     * already accept Fixed IPIs, which implies interrupt
     * infrastructure is live.
     * --------------------------------------------------------
     */

    saved_rflags =
        tlb_read_rflags();

    __asm__ __volatile__(
        "sti"
        :
        :
        : "memory"
    );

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

        spinlock_pause();
    }

    /*
     * Exclusive owner: mask IRQs for send + ACK wait.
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
     * Publish VA, then pending count, then send Fixed IPIs.
     * --------------------------------------------------------
     */

    tlb_shootdown_va =
        virtual_address;

    atomic_store_u64(
        &tlb_shootdown_pending,
        target_count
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
                "[TLB] Fixed IPI send FAILED\n"
            );

            atomic_fetch_sub_u64(
                &tlb_shootdown_pending,
                1ULL
            );
        }
    }

    /*
     * --------------------------------------------------------
     * Wait for every remote ACK.
     * --------------------------------------------------------
     */

    wait_spins = 0;

    while (atomic_load_u64(
               &tlb_shootdown_pending
           ) != 0ULL)
    {
        spinlock_pause();
        ++wait_spins;

        if (wait_spins == 2000000ULL)
        {
            serial_write_string(
                "[TLB] shootdown ACK timeout\n"
            );
            break;
        }
    }

    atomic_mb();

    atomic_store_u64(
        &tlb_shootdown_busy,
        0ULL
    );

    tlb_write_rflags(
        saved_rflags
    );
}
