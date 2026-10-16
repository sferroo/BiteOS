
#include "cpu.h"

#include <stdint.h>

#include "serial.h"
#include "process.h"
#include "acpi.h"
#include "apic.h"


/*
 * ============================================================
 * Dashboard
 * ============================================================
 *
 * The dashboard is updated from the idle thread.
 *
 * It is intentionally not touched from the scheduler IRQ
 * hot path.
 *
 * ============================================================
 */

extern void biteos_dashboard_update(void);


/*
 * ============================================================
 * CPU table
 * ============================================================
 */

static cpu_t cpus[CPU_MAX];


/*
 * ============================================================
 * Current CPU
 * ============================================================
 *
 * Phase 5.4.1:
 *
 * The current logical CPU is resolved from the Local APIC ID.
 *
 * This removes the global current_cpu_id selector and makes
 * cpu_current() safe when BSP and AP execute concurrently.
 *
 * Later, GS-based CPU-local storage can make this lookup a
 * constant-time hot-path operation.
 *
 * ============================================================
 */


/*
 * ============================================================
 * CPU counters
 * ============================================================
 */

static uint64_t registered_cpu_count = 0;

static uint64_t online_cpu_count_value = 0;


/*
 * ============================================================
 * Idle thread
 * ============================================================
 */

static void cpu_idle_entry(void)
{
    uint64_t idle_refresh_ticks = 0;

    for (;;)
    {
        /*
         * Wait for an interrupt.
         */
        __asm__ __volatile__(
            "hlt"
        );


        /*
         * Dashboard refresh stays outside the scheduler
         * interrupt hot path.
         */
        idle_refresh_ticks++;

        if (idle_refresh_ticks >= 100)
        {
            idle_refresh_ticks = 0;

            biteos_dashboard_update();
        }
    }
}


/*
 * ============================================================
 * CPU initialization
 * ============================================================
 */

void cpu_init(void)
{
    /*
     * --------------------------------------------------------
     * Reset global state.
     * --------------------------------------------------------
     */

    registered_cpu_count = 0;

    online_cpu_count_value = 0;


    /*
     * --------------------------------------------------------
     * Reset every descriptor.
     * --------------------------------------------------------
     */

    for (uint64_t i = 0;
         i < CPU_MAX;
         ++i)
    {
        cpus[i].id = i;

        cpus[i].apic_id = 0;

        cpus[i].present = 0;

        cpus[i].online = 0;

        cpus[i].initialized = 0;

        cpus[i].is_bsp = 0;

        cpus[i].current = 0;

        cpus[i].idle = 0;

        cpus[i].thread_to_reap = 0;

        runqueue_init(
            &cpus[i].runqueue
        );

        cpus[i].scheduler_ticks = 0;

        cpus[i].context_switches = 0;

        cpus[i].no_switches = 0;

        cpus[i].idle_ticks = 0;

        cpus[i].busy_ticks = 0;

        cpus[i].lapic_ticks = 0;

        cpus[i].lapic_timer_test_mode = 0;

        cpus[i].accepts_tlb_ipi = 0;
        cpus[i].need_resched = 0;
        cpus[i].resched_ipi_sent = 0;
        cpus[i].resched_ipi_received = 0;
    }


    /*
     * --------------------------------------------------------
     * Obtain APIC state.
     * --------------------------------------------------------
     */

    const apic_info_t *apic =
        apic_get_info();

    if (apic == 0)
    {
        serial_write_string(
            "CPU: APIC state unavailable\n"
        );

        return;
    }


    /*
     * --------------------------------------------------------
     * Obtain ACPI topology.
     * --------------------------------------------------------
     */

    const acpi_info_t *acpi =
        acpi_get_info();

    if (acpi == 0)
    {
        serial_write_string(
            "CPU: ACPI state unavailable\n"
        );

        return;
    }


    if (!acpi->valid)
    {
        serial_write_string(
            "CPU: ACPI topology invalid\n"
        );

        return;
    }


    /*
     * --------------------------------------------------------
     * BSP APIC ID.
     * --------------------------------------------------------
     *
     * This comes from the BSP's Local APIC state.
     */
    uint32_t bsp_apic_id =
        apic->apic_id;


    /*
     * --------------------------------------------------------
     * Register BSP as logical CPU0.
     * --------------------------------------------------------
     */

    if (cpu_register(
            0,
            bsp_apic_id,
            1) != 0)
    {
        serial_write_string(
            "CPU: BSP registration FAILED\n"
        );

        return;
    }


    /*
     * --------------------------------------------------------
     * BSP is already running.
     * --------------------------------------------------------
     */

    cpus[0].initialized = 1;

    cpus[0].online = 1;

    online_cpu_count_value = 1;


    /*
     * --------------------------------------------------------
     * Register APs discovered by ACPI.
     * --------------------------------------------------------
     *
     * ACPI provides the physical APIC IDs.
     *
     * Logical IDs are assigned sequentially:
     *
     *     CPU0 = BSP
     *     CPU1 = first AP
     *     CPU2 = second AP
     *     ...
     *
     * APs remain offline here.
     * --------------------------------------------------------
     */

    uint64_t logical_id = 1;

    for (uint32_t i = 0;
         i < acpi->cpu_count &&
         logical_id < CPU_MAX;
         ++i)
    {
        const acpi_cpu_info_t *info =
            &acpi->cpus[i];


        /*
         * Skip unusable firmware entries.
         */
        if (!info->enabled &&
            !info->online_capable)
        {
            continue;
        }


        /*
         * The BSP is already CPU0.
         */
        if (info->apic_id == bsp_apic_id)
        {
            continue;
        }


        /*
         * Register AP.
         */
        if (cpu_register(
                logical_id,
                info->apic_id,
                0) != 0)
        {
            serial_write_string(
                "CPU: AP registration FAILED\n"
            );

            return;
        }


        ++logical_id;
    }


    /*
     * --------------------------------------------------------
     * The BSP is CPU0.
     * --------------------------------------------------------
     */


    /*
     * --------------------------------------------------------
     * Diagnostics.
     * --------------------------------------------------------
     */

    serial_write_string(
        "CPU Manager pronto\n"
    );

    serial_write_string(
        "CPU: BSP registered as CPU0\n"
    );

    serial_write_string(
        "CPU: ACPI CPU map initialized\n"
    );
}


/*
 * ============================================================
 * CPU registration
 * ============================================================
 */

int cpu_register(
    uint64_t id,
    uint32_t apic_id,
    uint8_t is_bsp
)
{
    /*
     * Validate logical ID.
     */
    if (id >= CPU_MAX)
    {
        return -1;
    }


    /*
     * APIC ID zero is valid hardware state, therefore it
     * cannot be used as an "unused" sentinel.
     *
     * The present flag is used instead.
     */
    if (cpus[id].present)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * Initialize descriptor.
     * --------------------------------------------------------
     */

    cpus[id].id = id;

    cpus[id].apic_id = apic_id;

    cpus[id].present = 1;

    cpus[id].online = 0;

    cpus[id].initialized = 0;

    cpus[id].is_bsp =
        is_bsp ? 1 : 0;

    cpus[id].current = 0;

    cpus[id].idle = 0;


    /*
     * Runqueue must start empty.
     */
    runqueue_init(
        &cpus[id].runqueue
    );


    /*
     * Reset telemetry.
     */
    cpus[id].scheduler_ticks = 0;

    cpus[id].context_switches = 0;

    cpus[id].no_switches = 0;

    cpus[id].idle_ticks = 0;

    cpus[id].busy_ticks = 0;

    cpus[id].lapic_ticks = 0;

    cpus[id].lapic_timer_test_mode = 0;

    cpus[id].accepts_tlb_ipi = 0;
    cpus[id].need_resched = 0;
    cpus[id].resched_ipi_sent = 0;
    cpus[id].resched_ipi_received = 0;


    ++registered_cpu_count;


    return 0;
}


/*
 * ============================================================
 * Mark CPU initialized
 * ============================================================
 */

int cpu_mark_initialized(
    uint64_t id
)
{
    if (id >= CPU_MAX)
        return -1;


    cpu_t *cpu =
        &cpus[id];


    if (!cpu->present)
        return -1;


    cpu->initialized = 1;


    return 0;
}


/*
 * ============================================================
 * Mark CPU online
 * ============================================================
 */

int cpu_mark_online(
    uint64_t id
)
{
    if (id >= CPU_MAX)
        return -1;


    cpu_t *cpu =
        &cpus[id];


    if (!cpu->present)
        return -1;


    /*
     * A CPU cannot become online before initialization.
     */
    if (!cpu->initialized)
        return -1;


    /*
     * Already online.
     */
    if (cpu->online)
        return 0;


    cpu->online = 1;

    ++online_cpu_count_value;


    return 0;
}


/*
 * ============================================================
 * Current CPU
 * ============================================================
 */

cpu_t *cpu_current(void)
{
    /*
     * The Local APIC ID identifies the physical CPU currently
     * executing this code.
     *
     * The logical CPU table translates that physical APIC ID
     * into BiteOS' logical CPU descriptor.
     */
    uint32_t apic_id =
        apic_read(LAPIC_REG_ID) >> 24;

    return cpu_get_by_apic_id(apic_id);
}


/*
 * ============================================================
 * Set current CPU
 * ============================================================
 */

int cpu_set_current(
    uint64_t id
)
{
    /*
     * Phase 5.4.1:
     *
     * There is no global current-CPU variable anymore.
     * This function is retained as a compatibility/validation
     * API for code that explicitly names a logical CPU.
     *
     * Success means that the requested logical CPU is the CPU
     * actually executing this code.
     */
    cpu_t *current =
        cpu_current();

    if (current == 0)
        return -1;

    if (id >= CPU_MAX)
        return -1;

    if (!cpus[id].present)
        return -1;

    if (current->id != id)
        return -1;

    return 0;
}


/*
 * ============================================================
 * CPU lookup
 * ============================================================
 */

cpu_t *cpu_get(
    uint64_t id
)
{
    if (id >= CPU_MAX)
        return 0;


    if (!cpus[id].present)
        return 0;


    return &cpus[id];
}


/*
 * ============================================================
 * CPU lookup by APIC ID
 * ============================================================
 *
 * Offline CPUs MUST be searched.
 *
 * This function is used by the AP after it enters long mode.
 *
 * ============================================================
 */

cpu_t *cpu_get_by_apic_id(
    uint32_t apic_id
)
{
    for (uint64_t i = 0;
         i < CPU_MAX;
         ++i)
    {
        if (!cpus[i].present)
            continue;


        if (cpus[i].apic_id == apic_id)
        {
            return &cpus[i];
        }
    }


    return 0;
}


/*
 * ============================================================
 * CPU count
 * ============================================================
 */

uint64_t cpu_count(void)
{
    return registered_cpu_count;
}


/*
 * ============================================================
 * Online CPU count
 * ============================================================
 */


/*
 * ============================================================
 * TLB IPI readiness
 * ============================================================
 *
 * Publish that THIS CPU has executed STI and can service
 * Fixed-delivery TLB shootdown IPIs.
 *
 * Must be called on the CPU being marked, after STI.
 */

void cpu_enable_tlb_ipi(void)
{
    cpu_t *cpu =
        cpu_current();

    if (cpu == 0)
        return;

    cpu->accepts_tlb_ipi = 1;

    __sync_synchronize();
}


uint64_t cpu_online_count(void)
{
    return online_cpu_count_value;
}


/*
 * ============================================================
 * Create idle thread
 * ============================================================
 */

int cpu_create_idle_thread(void)
{
    cpu_t *cpu =
        cpu_current();


    if (cpu == 0)
    {
        serial_write_string(
            "CPU: no current CPU\n"
        );

        return -1;
    }


    /*
     * Do not create twice.
     */
    if (cpu->idle != 0)
    {
        serial_write_string(
            "CPU: idle thread already exists\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Create idle process.
     * --------------------------------------------------------
     */

    process_t *process =
        process_create(
            (uint64_t)(uintptr_t)
                cpu_idle_entry
        );


    if (process == 0)
    {
        serial_write_string(
            "CPU: idle process creation FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Create idle thread.
     * --------------------------------------------------------
     */

    thread_t *idle =
        thread_create(
            process
        );


    if (idle == 0)
    {
        serial_write_string(
            "CPU: idle thread creation FAILED\n"
        );

        process_destroy(
            process
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Mark idle thread.
     * --------------------------------------------------------
     */

    idle->is_idle = 1;


    /*
     * --------------------------------------------------------
     * Pin idle thread to its CPU.
     * --------------------------------------------------------
     */

    if (cpu->id < 64)
    {
        idle->affinity_mask =
            (1ULL << cpu->id);
    }


    /*
     * --------------------------------------------------------
     * Idle thread is never put in normal runqueue.
     * --------------------------------------------------------
     */

    idle->runqueue_next = 0;

    idle->runqueue_prev = 0;

    idle->runqueue_linked = 0;


    /*
     * Store in CPU descriptor.
     */
    cpu->idle = idle;


    serial_write_string(
        "CPU: idle thread created\n"
    );


    return 0;
}


/*
 * ============================================================
 * Current CPU idle thread
 * ============================================================
 */

thread_t *cpu_idle_thread(void)
{
    cpu_t *cpu =
        cpu_current();


    if (cpu == 0)
        return 0;


    return cpu->idle;
}


/*
 * ============================================================
 * Scheduler ticks
 * ============================================================
 */

uint64_t cpu_scheduler_ticks(void)
{
    cpu_t *cpu =
        cpu_current();


    if (cpu == 0)
        return 0;


    return cpu->scheduler_ticks;
}


/*
 * ============================================================
 * Context switches
 * ============================================================
 */

uint64_t cpu_context_switches(void)
{
    cpu_t *cpu =
        cpu_current();


    if (cpu == 0)
        return 0;


    return cpu->context_switches;
}


/*
 * ============================================================
 * No-switch events
 * ============================================================
 */

uint64_t cpu_no_switches(void)
{
    cpu_t *cpu =
        cpu_current();


    if (cpu == 0)
        return 0;


    return cpu->no_switches;
}


/*
 * ============================================================
 * Idle ticks
 * ============================================================
 */

uint64_t cpu_idle_ticks(void)
{
    cpu_t *cpu =
        cpu_current();


    if (cpu == 0)
        return 0;


    return cpu->idle_ticks;
}


/*
 * ============================================================
 * Busy ticks
 * ============================================================
 */

uint64_t cpu_busy_ticks(void)
{
    cpu_t *cpu =
        cpu_current();


    if (cpu == 0)
        return 0;


    return cpu->busy_ticks;
}


/*
 * ============================================================
 * CPU self-test
 * ============================================================
 */

int cpu_self_test(void)
{
    serial_write_string(
        "CPU: self-test\n"
    );


    /*
     * --------------------------------------------------------
     * CPU0 lookup
     * --------------------------------------------------------
     */

    cpu_t *cpu =
        cpu_get(0);


    if (cpu == 0)
    {
        serial_write_string(
            "CPU: CPU0 lookup FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: CPU0 lookup -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * CPU0 ID
     * --------------------------------------------------------
     */

    if (cpu->id != 0)
    {
        serial_write_string(
            "CPU: CPU0 ID FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: CPU0 ID -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * BSP flag
     * --------------------------------------------------------
     */

    if (!cpu->is_bsp)
    {
        serial_write_string(
            "CPU: BSP flag FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: BSP flag -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Current CPU
     * --------------------------------------------------------
     */

    if (cpu_current() != cpu)
    {
        serial_write_string(
            "CPU: current CPU FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: current CPU -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * BSP online
     * --------------------------------------------------------
     */

    if (!cpu->online)
    {
        serial_write_string(
            "CPU: CPU0 online FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: CPU0 online -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * BSP initialized
     * --------------------------------------------------------
     */

    if (!cpu->initialized)
    {
        serial_write_string(
            "CPU: CPU0 initialized FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: CPU0 initialized -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * No current thread during CPU manager init.
     * --------------------------------------------------------
     */

    if (cpu->current != 0)
    {
        serial_write_string(
            "CPU: current thread FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: current thread -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * No idle thread yet.
     * --------------------------------------------------------
     */

    if (cpu->idle != 0)
    {
        serial_write_string(
            "CPU: idle slot FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: idle slot -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Local runqueue.
     * --------------------------------------------------------
     */

    if (runqueue_count(
            &cpu->runqueue
        ) != 0)
    {
        serial_write_string(
            "CPU: local runqueue FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: local runqueue -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Priority bitmap.
     * --------------------------------------------------------
     */

    if (runqueue_priority_bitmap(
            &cpu->runqueue
        ) != 0)
    {
        serial_write_string(
            "CPU: runqueue bitmap FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: runqueue bitmap -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Telemetry.
     * --------------------------------------------------------
     */

    if (cpu->scheduler_ticks != 0 ||
        cpu->context_switches != 0 ||
        cpu->no_switches != 0 ||
        cpu->idle_ticks != 0 ||
        cpu->busy_ticks != 0)
    {
        serial_write_string(
            "CPU: telemetry FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CPU: telemetry -> OK\n"
    );


    serial_write_string(
        "CPU: self-test OK\n"
    );


    return 0;
}


/*
 * ============================================================
 * SMP CPU topology self-test
 * ============================================================
 */

int cpu_smp_self_test(void)
{
    serial_write_string(
        "CPU: SMP self-test\n"
    );


    /*
     * --------------------------------------------------------
     * At least BSP must exist.
     * --------------------------------------------------------
     */

    if (registered_cpu_count == 0)
    {
        serial_write_string(
            "CPU: no registered CPUs\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * CPU0 must be BSP.
     * --------------------------------------------------------
     */

    cpu_t *bsp =
        cpu_get(0);


    if (bsp == 0 ||
        !bsp->is_bsp)
    {
        serial_write_string(
            "CPU: BSP topology FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * BSP must be online and initialized.
     * --------------------------------------------------------
     */

    if (!bsp->online ||
        !bsp->initialized)
    {
        serial_write_string(
            "CPU: BSP state FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Validate every registered CPU.
     * --------------------------------------------------------
     */

    uint64_t found =
        0;


    for (uint64_t i = 0;
         i < CPU_MAX;
         ++i)
    {
        if (!cpus[i].present)
            continue;


        /*
         * Descriptor ID must match its slot.
         */
        if (cpus[i].id != i)
        {
            serial_write_string(
                "CPU: descriptor ID FAILED\n"
            );

            return -1;
        }


        /*
         * Every CPU must have a valid descriptor.
         */
        ++found;
    }


    if (found != registered_cpu_count)
    {
        serial_write_string(
            "CPU: registered count FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Online count validation.
     * --------------------------------------------------------
     */

    uint64_t online =
        0;


    for (uint64_t i = 0;
         i < CPU_MAX;
         ++i)
    {
        if (!cpus[i].present)
            continue;

        if (cpus[i].online)
            ++online;
    }


    if (online != online_cpu_count_value)
    {
        serial_write_string(
            "CPU: online count FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Self-test passed.
     * --------------------------------------------------------
     */

    serial_write_string(
        "CPU: SMP self-test OK\n"
    );


    return 0;
}
