#include "timer.h"

#include "apic.h"
#include "cpu.h"
#include "serial.h"
#include "io.h"

#define PIT_COMMAND_PORT       0x43U
#define PIT_CHANNEL0_PORT      0x40U
#define PIT_INPUT_FREQUENCY    1193182U


/*
 * ============================================================
 * PIT state
 * ============================================================
 */

static volatile uint64_t ticks;


/*
 * ============================================================
 * LAPIC Timer
 * ============================================================
 *
 * LAPIC timer state is CPU-local.
 *
 * Each CPU owns its own LAPIC timer, therefore:
 *
 *     CPU0 -> cpu[0].lapic_ticks
 *     CPU1 -> cpu[1].lapic_ticks
 *
 * There must be no global LAPIC tick counter shared between
 * CPUs.
 */


/*
 * ============================================================
 * LAPIC Timer Test Mode
 * ============================================================
 *
 * When enabled, the first LAPIC timer interrupt stops the
 * local LAPIC timer.
 *
 * This is used by the LAPIC timer one-shot self-test.
 *
 * During normal scheduler operation this remains disabled,
 * allowing the LAPIC timer to generate periodic interrupts.
 */


/*
 * ============================================================
 * PIT Timer
 * ============================================================
 */

void timer_init(uint32_t *frequency)
{
    if (frequency == 0)
        return;

    uint32_t divisor =
        PIT_INPUT_FREQUENCY / *frequency;

    if (divisor == 0)
        divisor = 1;

    if (divisor > 0xFFFFU)
        divisor = 0xFFFFU;

    outb(
        PIT_COMMAND_PORT,
        0x36U
    );

    outb(
        PIT_CHANNEL0_PORT,
        (uint8_t)(divisor & 0xFFU)
    );

    outb(
        PIT_CHANNEL0_PORT,
        (uint8_t)((divisor >> 8) & 0xFFU)
    );

    ticks = 0;
}


/*
 * ============================================================
 * PIT Timer Handler
 * ============================================================
 */

void timer_handler(void)
{
    ++ticks;
}


/*
 * ============================================================
 * PIT Timer Ticks
 * ============================================================
 */

uint64_t timer_ticks(void)
{
    return ticks;
}


/*
 * ============================================================
 * LAPIC Timer Initialization
 * ============================================================
 *
 * Initializes the LAPIC timer state for the CPU currently
 * executing this function.
 *
 * The actual LAPIC hardware is local to that CPU.
 */

void lapic_timer_init(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
    {
        serial_write_string(
            "[LAPIC-TIMER] no current CPU\n"
        );

        return;
    }

    /*
     * CPU-local software state.
     */

    cpu->lapic_ticks = 0;
    cpu->lapic_timer_test_mode = 0;

    serial_write_string(
        "[LAPIC-TIMER] initialization\n"
    );

    /*
     * Verify that LAPIC timer IRQ48 works.
     *
     * The self-test operates on the LAPIC belonging to the
     * CPU currently executing the function.
     */

    if (apic_timer_self_test() != 0)
    {
        serial_write_string(
            "[LAPIC-TIMER] initialization FAILED\n"
        );

        return;
    }

    serial_write_string(
        "[LAPIC-TIMER] interrupt source active\n"
    );
}


/*
 * ============================================================
 * LAPIC Timer IRQ Handler
 * ============================================================
 *
 * IRQ path:
 *
 *     LAPIC Timer
 *          |
 *          v
 *     vector 48
 *          |
 *          v
 *     CPU-local IDT
 *          |
 *          v
 *     lapic_timer_irq
 *          |
 *          v
 *     lapic_timer_handler
 *          |
 *          v
 *     CPU-local lapic_ticks++
 *          |
 *          v
 *     optional test-mode stop
 *          |
 *          v
 *     EOI
 *
 *
 * IMPORTANT:
 *
 * apic_timer_stop() operates on the LAPIC of the CPU currently
 * executing this handler.
 *
 * Therefore:
 *
 *     CPU0 -> stops CPU0 LAPIC timer
 *     CPU1 -> stops CPU1 LAPIC timer
 *
 * During normal scheduler operation the timer is NOT stopped.
 */

void lapic_timer_handler(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
    {
        /*
         * We cannot safely maintain CPU-local state without
         * knowing which CPU is executing.
         *
         * EOI must still be sent so the LAPIC interrupt does
         * not remain in-service.
         */

        apic_eoi();

        return;
    }

    /*
     * CPU-local LAPIC tick counter.
     */

    ++cpu->lapic_ticks;

    /*
     * One-shot self-test mode.
     *
     * Only stop the local LAPIC timer when explicitly requested
     * by the self-test.
     */

    if (cpu->lapic_timer_test_mode != 0)
    {
        apic_timer_stop();
    }

    /*
     * Signal end of interrupt.
     */

    apic_eoi();
}


/*
 * ============================================================
 * LAPIC Timer Ticks
 * ============================================================
 *
 * Returns the LAPIC tick counter belonging to the CPU currently
 * executing the function.
 */

uint64_t lapic_timer_ticks(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return 0;

    return cpu->lapic_ticks;
}


/*
 * ============================================================
 * TSC
 * ============================================================
 *
 * Used by the LAPIC timer self-test timeout.
 */

static uint64_t timer_read_tsc(void)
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

    return
        ((uint64_t)high << 32) |
        (uint64_t)low;
}


/*
 * ============================================================
 * LAPIC Timer IRQ Self-Test
 * ============================================================
 *
 * This test waits for a real LAPIC Timer IRQ48.
 *
 * The caller is expected to start the timer before entering
 * this function.
 *
 * The interrupt handler stops the LAPIC timer on the CPU that
 * received the interrupt.
 *
 * ============================================================
 */

int lapic_timer_irq_self_test(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return -1;

    /*
     * Save the current CPU-local tick count.
     */

    uint64_t before =
        cpu->lapic_ticks;

    uint64_t start =
        timer_read_tsc();

    const uint64_t timeout =
        5000000000ULL;


    /*
     * ========================================================
     * Enable one-shot test mode
     * ========================================================
     *
     * The first real LAPIC Timer IRQ48 will:
     *
     *     cpu->lapic_ticks++
     *
     * and:
     *
     *     apic_timer_stop()
     *
     * ========================================================
     */

    cpu->lapic_timer_test_mode = 1;


    /*
     * ========================================================
     * Wait for IRQ48
     * ========================================================
     */

    for (;;)
    {
        /*
         * IRQ48 received.
         */

        if (cpu->lapic_ticks > before)
        {
            /*
             * Return to normal periodic timer operation.
             */

            cpu->lapic_timer_test_mode = 0;

            return 0;
        }


        /*
         * ====================================================
         * Timeout
         * ====================================================
         */

        if ((timer_read_tsc() - start) >= timeout)
        {
            /*
             * Always leave test mode disabled on failure.
             */

            cpu->lapic_timer_test_mode = 0;

            return -1;
        }


        /*
         * ====================================================
         * Sleep until an interrupt arrives
         * ====================================================
         */

        __asm__ __volatile__(
            "hlt"
        );
    }
}


/*
 * ============================================================
 * LAPIC Timer SMP Test Helpers
 * ============================================================
 *
 * These helpers operate on the LAPIC timer belonging to the
 * CPU currently executing them.
 *
 * They are useful during SMP bring-up and diagnostics.
 * ============================================================
 */

void lapic_timer_reset_ticks(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return;

    cpu->lapic_ticks = 0;
}


int lapic_timer_irq_received(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return 0;

    return cpu->lapic_ticks != 0;
}