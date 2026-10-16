#ifndef CPU_H
#define CPU_H

#include <stdint.h>

#include "thread.h"
#include "spinlock.h"
#include "runqueue.h"

/**
 * ============================================================
 * CPU configuration
 * ============================================================
 *
 * BiteOS supports up to 64 logical CPUs.
 *
 * Logical CPU ID:
 *
 *     CPU0 = BSP
 *     CPU1..CPU63 = APs
 *
 * The physical APIC ID is kept separately because APIC IDs
 * are hardware identifiers and are not guaranteed to be
 * contiguous.
 *
 * ============================================================
 */

#define CPU_MAX 64ULL


/**
 * ============================================================
 * CPU descriptor
 * ============================================================
 */

typedef struct
{
    uint64_t id;
    uint32_t apic_id;

    uint8_t present;
    uint8_t online;
    uint8_t initialized;
    uint8_t is_bsp;

    thread_t *current;
    thread_t *idle;
    thread_t *thread_to_reap;

    runqueue_t runqueue;
    spinlock_t runqueue_lock;

    uint64_t scheduler_ticks;
    uint64_t context_switches;
    uint64_t no_switches;
    uint64_t idle_ticks;
    uint64_t busy_ticks;

    uint64_t lapic_ticks;
    uint8_t lapic_timer_test_mode;

    /*
     * Set after this CPU executes STI and can ACK Fixed IPIs
     * (TLB shootdown). Cleared at registration; APs stay 0
     * until ap_entry() enables interrupts.
     */
    uint8_t accepts_tlb_ipi;

    /*
     * Remote reschedule notification flag and IPI counters.
     */
    volatile uint32_t need_resched;
    uint64_t resched_ipi_sent;
    uint64_t resched_ipi_received;

} cpu_t;


/**
 * ============================================================
 * CPU Manager
 * ============================================================
 */

/**
 * Initialize CPU topology.
 *
 * The function:
 *
 *     - clears the CPU table
 *     - discovers CPUs through ACPI
 *     - identifies the BSP
 *     - assigns logical CPU IDs
 *     - leaves APs offline
 *
 * CPU0 is always the BSP.
 */

void cpu_init(void);


/**
 * ============================================================
 * Current CPU
 * ============================================================
 *
 * Return the CPU executing the current code.
 *
 * The current CPU is identified from the Local APIC ID.
 *
 * This is CPU-local hardware state and does not depend on a
 * global software-selected CPU ID.
 *
 * The logical CPU descriptor is resolved through the APIC ID
 * mapping.
 *
 * Later, GS-based per-CPU storage can replace this lookup on
 * the scheduler hot path for lower latency.
 *
 * ============================================================
 */

cpu_t *cpu_current(void);


/**
 * Return CPU by logical ID.
 */

cpu_t *cpu_get(
    uint64_t id
);


/**
 * Return CPU by physical APIC ID.
 *
 * IMPORTANT:
 *
 * Offline CPUs are searched too.
 */

cpu_t *cpu_get_by_apic_id(
    uint32_t apic_id
);


/**
 * ============================================================
 * CPU identity validation
 * ============================================================
 *
 * Validate that the supplied logical CPU ID corresponds to
 * the processor currently executing this code.
 *
 * This function no longer selects global CPU state.
 *
 * It is retained as a compatibility / validation API.
 *
 * ============================================================
 */

int cpu_set_current(
    uint64_t id
);


/**
 * Register one CPU descriptor.
 *
 * The descriptor becomes present but remains offline unless
 * explicitly marked online.
 */

int cpu_register(
    uint64_t id,
    uint32_t apic_id,
    uint8_t is_bsp
);


/**
 * Mark a CPU as initialized.
 *
 * This must only happen after its local architecture state
 * has been initialized successfully.
 */

int cpu_mark_initialized(
    uint64_t id
);


/**
 * Mark a CPU as online.
 *
 * A CPU may only become online after initialization.
 */

int cpu_mark_online(
    uint64_t id
);


/**
 * Return number of registered CPUs.
 */

uint64_t cpu_count(void);


/**
 * Return number of online CPUs.
 */

uint64_t cpu_online_count(void);


/**
 * Mark the executing CPU ready to ACK TLB shootdown Fixed IPIs.
 * Call once after that CPU's STI.
 */
void cpu_enable_tlb_ipi(void);


/**
 * ============================================================
 * Idle Thread
 * ============================================================
 */

/**
 * Create the dedicated idle thread for the current CPU.
 *
 * The idle thread is not inserted into the normal runqueue.
 */

int cpu_create_idle_thread(void);


/**
 * Return the idle thread belonging to the current CPU.
 */

thread_t *cpu_idle_thread(void);


/**
 * ============================================================
 * Scheduler telemetry
 * ============================================================
 */

uint64_t cpu_scheduler_ticks(void);
uint64_t cpu_context_switches(void);
uint64_t cpu_no_switches(void);
uint64_t cpu_idle_ticks(void);
uint64_t cpu_busy_ticks(void);


/**
 * ============================================================
 * Self-tests
 * ============================================================
 */

/**
 * Validate the BSP CPU manager state.
 */

int cpu_self_test(void);


/**
 * Validate the complete CPU topology.
 */

int cpu_smp_self_test(void);

#endif