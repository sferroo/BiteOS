#include "smp.h"
#include "biteos_config.h"

#include <stdint.h>

#include "serial.h"
#include "apic.h"
#include "cpu.h"
#include "gdt.h"
#include "idt.h"
#include "tss.h"
#include "timer.h"
#include "tlbseed.h"


/*
 * ============================================================
 * SMP state
 * ============================================================
 */


/*
 * Number of APs that have reached the online state during
 * the current startup sequence.
 */

static volatile uint32_t smp_online = 0;


/*
 * Last APIC ID reported by an AP.
 *
 * Used for diagnostics.
 */

static volatile uint32_t smp_last_apic_id = 0;


/*
 * ============================================================
 * Scheduler startup gate
 * ============================================================
 *
 * CPU1 must NOT start its scheduler timer until CPU0 has
 * completely prepared the initial scheduler state.
 *
 *     0 = scheduler startup not ready
 *     1 = scheduler startup ready
 *
 * CPU0 publishes this flag only after:
 *
 *     - CPUs are initialized
 *     - scheduler test threads exist
 *     - thread affinity is configured
 *     - threads are inserted into their runqueues
 *
 * CPU1 waits for this flag before enabling interrupts and
 * starting its periodic LAPIC scheduler timer.
 */

static volatile uint32_t smp_scheduler_ready = 0;


/*
 * ============================================================
 * Scheduler startup gate API
 * ============================================================
 */


/*
 * Returns non-zero when the BSP has completed scheduler
 * startup preparation.
 */

int smp_scheduler_is_ready(void)
{
    return smp_scheduler_ready != 0;
}


/*
 * Publish scheduler readiness.
 *
 * The compiler / CPU memory barrier guarantees that scheduler
 * state initialized before this function becomes visible to
 * CPU1 before the ready flag is observed.
 */

void smp_scheduler_set_ready(void)
{
    __sync_synchronize();

    smp_scheduler_ready = 1;

    __sync_synchronize();
}


/*
 * ============================================================
 * AP entry
 * ============================================================
 *
 * Called by the AP trampoline after:
 *
 *     real mode
 *        ↓
 *     protected mode
 *        ↓
 *     long mode
 *        ↓
 *     ap_entry()
 *
 * Interrupts remain disabled throughout initialization.
 *
 * ============================================================
 */

void ap_entry(void)
{
    /*
     * --------------------------------------------------------
     * Keep interrupts disabled during initialization.
     * --------------------------------------------------------
     */

    __asm__ __volatile__(
        "cli"
    );


    /*
     * --------------------------------------------------------
     * Read THIS CPU's LAPIC ID.
     * --------------------------------------------------------
     *
     * Do NOT use apic_get_info()->apic_id here.
     *
     * That structure describes BSP initialization state.
     *
     * The LAPIC ID register is CPU-local.
     * --------------------------------------------------------
     */

    uint32_t id_register =
        apic_read(
            LAPIC_REG_ID
        );

    uint32_t apic_id =
        id_register >> 24;


    /*
     * --------------------------------------------------------
     * Store AP identity.
     * --------------------------------------------------------
     */

    smp_last_apic_id =
        apic_id;


    /*
     * --------------------------------------------------------
     * Find logical CPU descriptor.
     * --------------------------------------------------------
     */

    cpu_t *cpu =
        cpu_get_by_apic_id(
            apic_id
        );

    if (cpu == 0)
    {
        serial_write_string(
            "[AP] CPU descriptor NOT FOUND\n"
        );

        goto ap_halt;
    }


    /*
     * --------------------------------------------------------
     * Validate CPU-local identity.
     * --------------------------------------------------------
     *
     * There is no global current CPU selector.
     *
     * cpu_current() resolves the executing CPU from its
     * local LAPIC ID.
     * --------------------------------------------------------
     */

    cpu_t *current_cpu =
        cpu_current();

    if (current_cpu == 0 ||
        current_cpu != cpu)
    {
        serial_write_string(
            "[AP] CPU-local identity FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] CPU-local identity OK\n"
    );


    /*
     * --------------------------------------------------------
     * Validate CPU-local current thread.
     * --------------------------------------------------------
     */

    thread_t *current_thread =
        thread_current();

    if (current_thread != current_cpu->current)
    {
        serial_write_string(
            "[AP] CPU-local current thread FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] CPU-local current thread OK\n"
    );


    /*
     * --------------------------------------------------------
     * Validate local LAPIC identity.
     * --------------------------------------------------------
     */

    uint32_t local_apic_id =
        apic_read(
            LAPIC_REG_ID
        ) >> 24;

    if (local_apic_id != apic_id)
    {
        serial_write_string(
            "[AP] LAPIC identity FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] entered long mode\n"
    );


    /*
     * ========================================================
     * Per-CPU TSS
     * ========================================================
     */

    if (tss_init_cpu(
            cpu->id
        ) != 0)
    {
        serial_write_string(
            "[AP] TSS initialization FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] TSS ........ OK\n"
    );


    /*
     * ========================================================
     * Per-CPU GDT
     * ========================================================
     */

    if (gdt_init_cpu(
            cpu->id
        ) != 0)
    {
        serial_write_string(
            "[AP] GDT initialization FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] GDT ........ OK\n"
    );


    /*
     * ========================================================
     * Per-CPU IDT
     * ========================================================
     */

    if (idt_init_cpu(
            cpu->id
        ) != 0)
    {
        serial_write_string(
            "[AP] IDT initialization FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] IDT ........ OK\n"
    );


    /*
     * ========================================================
     * LAPIC validation
     * ========================================================
     *
     * The LAPIC MMIO mapping is kernel-global.
     *
     * The actual LAPIC registers are CPU-local.
     *
     * Therefore reading LAPIC_REG_ID here verifies that this
     * AP is communicating with its own Local APIC.
     * ========================================================
     */

    uint32_t verify_apic_id =
        apic_read(
            LAPIC_REG_ID
        ) >> 24;

    if (verify_apic_id != apic_id)
    {
        serial_write_string(
            "[AP] LAPIC verification FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] LAPIC ...... OK\n"
    );


    /*
     * ========================================================
     * Enable local LAPIC interrupt delivery.
     * ========================================================
     *
     * The BSP enabled the APIC globally through IA32_APIC_BASE,
     * but CPU1 must enable its own Local APIC SVR before STI.
     *
     * Do this before publishing CPU1 as initialized/online.
     * ========================================================
     */

    if (apic_local_enable() != 0)
    {
        serial_write_string(
            "[AP] LAPIC local enable FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] LAPIC local enable OK\n"
    );


    /*
     * ========================================================
     * CPU-local idle thread
     * ========================================================
     *
     * Process/Thread managers are initialized before smp_init().
     *
     * Create CPU1's dedicated idle thread before publishing
     * this CPU as initialized/online.
     * ========================================================
     */

    if (cpu_create_idle_thread() != 0)
    {
        serial_write_string(
            "[AP] idle thread creation FAILED\n"
        );

        goto ap_halt;
    }

    serial_write_string(
        "[AP] idle thread created\n"
    );


    /*
     * ========================================================
     * Mark CPU initialized.
     * ========================================================
     */

    if (cpu_mark_initialized(
            cpu->id
        ) != 0)
    {
        serial_write_string(
            "[AP] CPU initialized FAILED\n"
        );

        goto ap_halt;
    }


    /*
     * --------------------------------------------------------
     * Memory barrier before publishing ONLINE.
     * --------------------------------------------------------
     */

    __sync_synchronize();


    /*
     * ========================================================
     * Mark CPU online.
     * ========================================================
 */

    if (cpu_mark_online(
            cpu->id
        ) != 0)
    {
        serial_write_string(
            "[AP] CPU online FAILED\n"
        );

        goto ap_halt;
    }


    /*
     * --------------------------------------------------------
     * Publish all local state before announcing ONLINE.
     * --------------------------------------------------------
     */

    __sync_synchronize();


    ++smp_online;


    __sync_synchronize();


    serial_write_string(
        "[AP] CPU initialized\n"
    );

    serial_write_string(
        "[AP] ONLINE\n"
    );


    /*
     * ========================================================
     * Scheduler startup gate
     * ========================================================
     *
     * IMPORTANT:
     *
     * CPU1 is ONLINE, but it must NOT start scheduler execution
     * yet.
     *
     * CPU0 still needs to:
     *
     *     - create scheduler test A
     *     - create scheduler test B
     *     - assign affinity
     *     - insert A into CPU0 runqueue
     *     - insert B into CPU1 runqueue
     *
     * Interrupts remain disabled while waiting.
     * ========================================================
     */

    serial_write_string(
        "[AP] waiting for scheduler ready\n"
    );


    while (smp_scheduler_ready == 0)
    {
        __asm__ __volatile__(
            "pause"
        );
    }


    /*
     * --------------------------------------------------------
     * Acquire memory ordering after observing the gate.
     * --------------------------------------------------------
     */

    __sync_synchronize();


    serial_write_string(
        "[AP] scheduler ready\n"
    );


    /*
     * ========================================================
     * CPU1 LAPIC Timer
     * ========================================================
     *
     * The scheduler gate has now opened.
     *
     * Only now may CPU1 enable interrupts and start its
     * periodic local LAPIC timer.
     * ========================================================
     */


    /*
     * --------------------------------------------------------
     * Reset CPU-local diagnostic counter.
     * --------------------------------------------------------
     */

    lapic_timer_reset_ticks();


    /*
     * --------------------------------------------------------
     * Enable interrupt recognition on CPU1.
     * --------------------------------------------------------
     */

    serial_write_string(
        "[AP] enabling interrupts\n"
    );

    __asm__ __volatile__(
        "sti"
    );

    /*
     * Fixed TLB shootdown IPIs are safe to deliver now.
     */
    cpu_enable_tlb_ipi();

    serial_write_string(
        "[AP] STI returned\n"
    );

    /*
     * Cross-CPU TLB seed: CPU1 waits here for BSP stages.
     * Must run after accepts_tlb_ipi is published.
     */
    tlbseed_ap_hook();


    /*
     * --------------------------------------------------------
     * Start CPU1's local LAPIC Timer.
     * --------------------------------------------------------
     *
     * This is now scheduler timer operation.
     *
     * The timer belongs only to CPU1.
     * ========================================================
     */

    apic_timer_start(
        LAPIC_TIMER_TEST_COUNT
    );

    serial_write_string(
        "[AP] LAPIC Timer started\n"
    );


    /*
     * ========================================================
     * CPU1 idle loop
     * ========================================================
     *
     * CPU1 sleeps until its local LAPIC Timer generates
     * vector 48.
     *
     * The timer interrupt enters:
     *
     *     lapic_timer_irq
     *          ↓
     *     lapic_timer_handler
     *          ↓
     *     scheduler_tick
     *
     * ========================================================
     */

    for (;;)
    {
        __asm__ __volatile__(
            "hlt"
        );
    }


/*
 * ============================================================
 * AP failure halt
 * ============================================================
 */

ap_halt:

    for (;;)
    {
        __asm__ __volatile__(
            "cli\n"
            "hlt"
        );
    }
}


/*
 * ============================================================
 * SMP initialization
 * ============================================================
 */

int smp_init(void)
{
    serial_write_string(
        "[SMP] init\n"
    );

    /*
     * --------------------------------------------------------
     * Reset startup state.
     * --------------------------------------------------------
     */

    smp_online = 0;
    smp_last_apic_id = 0;
    smp_scheduler_ready = 0;

    /*
     * --------------------------------------------------------
     * Obtain BSP APIC state.
     * --------------------------------------------------------
     */

    const apic_info_t *apic =
        apic_get_info();

    if (apic == 0)
    {
        serial_write_string(
            "[SMP] APIC state unavailable\n"
        );

        return -1;
    }

    /*
     * --------------------------------------------------------
     * AP trampoline vector.
     * --------------------------------------------------------
     *
     * Trampoline physical address:
     *
     *     0x8000
     *
     * Therefore:
     *
     *     0x8000 / 0x1000 = 0x08
     * --------------------------------------------------------
     */

    const uint8_t trampoline_vector =
        0x08;

    uint32_t started_count = 0;

    /*
     * --------------------------------------------------------
     * Start every present offline AP.
     * --------------------------------------------------------
     *
     * CPU0 is the BSP.
     *
     * cpu_init() has already created the logical CPU mapping,
     * so iterate over the complete CPU table instead of stopping
     * after the first AP.
     * --------------------------------------------------------
     */

    for (uint64_t i = 1;
         i < CPU_MAX;
         ++i)
    {
        cpu_t *target_cpu =
            cpu_get(i);

        if (target_cpu == 0)
            continue;

        if (target_cpu->is_bsp)
            continue;

        if (target_cpu->online)
            continue;

        if (!target_cpu->present)
            continue;

        serial_write_string(
            "[SMP] AP candidate found\n"
        );

        serial_write_string(
            "[SMP] starting AP\n"
        );

        /*
         * ----------------------------------------------------
         * Never target BSP.
         * ----------------------------------------------------
         */

        if (target_cpu->apic_id ==
            apic->apic_id)
        {
            serial_write_string(
                "[SMP] target is BSP\n"
            );

            return -1;
        }

        /*
         * ----------------------------------------------------
         * Start AP:
         *
         *     INIT
         *       ↓
         *     SIPI
         *       ↓
         *     SIPI
         * ----------------------------------------------------
         */

#if defined(BITEOS_FAULT_INJECT_AP_TIMEOUT) && (BITEOS_FAULT_INJECT_AP_TIMEOUT != 0)
        (void)trampoline_vector;
        /*
         * Controlled fault injection test mode:
         * Suppress AP startup for AP candidates to deterministically trigger
         * the AP ONLINE timeout and verify that the BSP fail-stops cleanly.
         */
        serial_write_string(
            "[SMP] FAULT INJECTED: suppressing AP startup\n"
        );
#else
        if (ap_start_cpu(
                target_cpu->apic_id,
                trampoline_vector
            ) != 0)
        {
            serial_write_string(
                "[SMP] AP startup FAILED\n"
            );

            return -1;
        }
#endif

        /*
         * ----------------------------------------------------
         * Wait for THIS AP to finish local initialization.
         * ----------------------------------------------------
         *
         * smp_online is a counter. Once CPU1 is online it is
         * already non-zero, so it cannot be used to wait for
         * CPU2, CPU3, etc. Instead wait for the exact target.
         * ----------------------------------------------------
         */

        uint64_t timeout =
            1000000ULL;

        while (!target_cpu->online &&
               timeout != 0)
        {
            __asm__ __volatile__(
                "pause"
            );

            --timeout;
        }

        if (!target_cpu->online)
        {
            serial_write_string(
                "[SMP] AP ONLINE timeout\n"
            );

            return -1;
        }

        if (!target_cpu->initialized)
        {
            serial_write_string(
                "[SMP] target CPU not initialized\n"
            );

            return -1;
        }

        /*
         * ----------------------------------------------------
         * Verify physical identity.
         * ----------------------------------------------------
         */

        if (smp_last_apic_id !=
            target_cpu->apic_id)
        {
            serial_write_string(
                "[SMP] APIC identity mismatch\n"
            );

            return -1;
        }

        ++started_count;

        serial_write_string(
            "[SMP] AP startup OK\n"
        );
    }

    /*
     * --------------------------------------------------------
     * All present APs have been started.
     * --------------------------------------------------------
     */

    if (started_count == 0)
    {
        serial_write_string(
            "[SMP] no AP candidate\n"
        );
    }
    else
    {
        serial_write_string(
            "[SMP] all APs started\n"
        );
    }

    /*
     * --------------------------------------------------------
     * All APs are ONLINE here, but their schedulers are still
     * blocked by smp_scheduler_ready.
     *
     * The BSP can now create and configure scheduler threads.
     * After their runqueues are ready it must call:
     *
     *     smp_scheduler_set_ready();
     * --------------------------------------------------------
     */

    return 0;
}
