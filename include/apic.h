#ifndef APIC_H
#define APIC_H

#include <stdint.h>

/*
 * ============================================================
 * CPU / APIC
 * ============================================================
 */

#define APIC_CPUID_EDX_BIT          9U

#define APIC_MSR_BASE               0x1BU
#define APIC_MSR_BSP                (1ULL << 8)
#define APIC_MSR_X2APIC             (1ULL << 10)
#define APIC_MSR_ENABLE             (1ULL << 11)
#define APIC_BASE_MASK              0xFFFFFFFFFFFFF000ULL

/*
 * LAPIC virtual mapping.
 *
 * IMPORTANT:
 * This address must stay outside the VMM direct-map range:
 *
 *   0xFFFF800000000000
 *   ...
 *   0xFFFF8000FFFFFFFF
 *
 * KSTACK starts at:
 *
 *   0xFFFF900000000000
 */
#define LAPIC_VIRTUAL_BASE          0xFFFF800100000000ULL
#define LAPIC_MMIO_SIZE             0x1000U


/*
 * ============================================================
 * LAPIC registers
 * ============================================================
 */

#define LAPIC_REG_ID                0x020U
#define LAPIC_REG_VERSION           0x030U

#define LAPIC_REG_EOI               0x0B0U

#define LAPIC_REG_SVR               0x0F0U

#define LAPIC_REG_ICR_LOW           0x300U
#define LAPIC_REG_ICR_HIGH          0x310U

#define LAPIC_REG_LVT_TIMER         0x320U

#define LAPIC_REG_TIMER_INIT        0x380U
#define LAPIC_REG_TIMER_CUR         0x390U
#define LAPIC_REG_TIMER_DIV         0x3E0U


/*
 * ============================================================
 * Spurious interrupt vector
 * ============================================================
 */

#define LAPIC_SPURIOUS_VECTOR       0xFFU
#define LAPIC_SVR_ENABLE            (1U << 8)


/*
 * ============================================================
 * LAPIC timer
 * ============================================================
 */

#define LAPIC_TIMER_VECTOR          0x30U

#define LAPIC_TIMER_MASKED          (1U << 16)
#define LAPIC_TIMER_PERIODIC        (1U << 17)

#define LAPIC_TIMER_DELIVERY_FIXED  0U

#define LAPIC_TIMER_DIVIDE_16       0x3U

#define LAPIC_TIMER_TEST_COUNT      10000000U


/*
 * ============================================================
 * Local APIC ICR
 * ============================================================
 *
 * ICR = Interrupt Command Register
 *
 * Used for:
 *
 *   - INIT IPI
 *   - SIPI
 *   - future inter-processor interrupts
 */

#define LAPIC_ICR_DELIVERY_FIXED   (0U << 8)
#define LAPIC_ICR_DELIVERY_INIT    (5U << 8)
#define LAPIC_ICR_DELIVERY_STARTUP (6U << 8)

#define LAPIC_ICR_LEVEL_ASSERT     (1U << 14)
#define LAPIC_ICR_TRIGGER_LEVEL    (1U << 15)

#define LAPIC_ICR_DEST_PHYSICAL    0U
#define LAPIC_ICR_DEST_LOGICAL     (1U << 11)

#define LAPIC_ICR_DELIVERY_PENDING (1U << 12)


/*
 * ============================================================
 * APIC information
 * ============================================================
 */

typedef struct
{
    uint64_t base_physical;
    uint64_t base_virtual;

    uint32_t apic_id;
    uint32_t version;

    uint8_t supported;
    uint8_t global_enabled;
    uint8_t mmio_mapped;

    uint8_t bsp;
    uint8_t enabled;
    uint8_t x2apic_enabled;
} apic_info_t;


/*
 * ============================================================
 * APIC initialization
 * ============================================================
 */

int apic_init(void);

int apic_mmio_init(void);

const apic_info_t *apic_get_info(void);


/*
 * ============================================================
 * LAPIC MMIO access
 * ============================================================
 */

uint32_t apic_read(uint32_t offset);

void apic_write(
    uint32_t offset,
    uint32_t value
);

void apic_eoi(void);


/*
 * ============================================================
 * APIC self-tests
 * ============================================================
 */

int apic_self_test(void);

int apic_mmio_self_test(void);


/*
 * ============================================================
 * Local LAPIC enable
 * ============================================================
 *
 * Enables the Local APIC interrupt-delivery state on the CPU
 * executing the function.
 *
 * CPU-local:
 *
 *   - does not change the stored APIC ID
 *   - does not reinitialize the global APIC mapping
 *   - only updates the local SVR
 */
int apic_local_enable(void);


/*
 * ============================================================
 * LAPIC timer
 * ============================================================
 */

void apic_timer_stop(void);

void apic_timer_start(
    uint32_t initial_count
);

uint32_t apic_timer_current_count(void);

int apic_timer_self_test(void);


/*
 * ============================================================
 * Inter-Processor Interrupts
 * ============================================================
 *
 * These are used by the BSP to communicate with APs.
 *
 * Phase 5.2:
 *
 *     INIT
 *       ↓
 *     SIPI
 *       ↓
 *     SIPI
 *
 * The actual AP startup trampoline will be added separately.
 */


/*
 * Wait until the ICR is no longer pending.
 */
int apic_wait_icr_idle(void);


/*
 * Send INIT IPI to a physical APIC ID.
 */
int apic_send_init(
    uint32_t apic_id
);


/*
 * Send Startup IPI.
 *
 * vector:
 *
 *     physical address = vector * 0x1000
 *
 * The trampoline must therefore reside in the
 * corresponding low-memory page.
 */
int apic_send_sipi(
    uint32_t apic_id,
    uint8_t vector
);


/*
 * Perform complete AP startup sequence:
 *
 *     INIT
 *     SIPI
 *     SIPI
 *
 * The AP startup trampoline is responsible for
 * entering protected mode / long mode and eventually
 * calling the AP C entry point.
 */
int ap_start_cpu(
    uint32_t apic_id,
    uint8_t vector
);


/*
 * Send a Fixed-delivery IPI to a physical APIC ID.
 *
 * Used by TLB shootdown (and future SMP IPIs). LAPIC ICR only —
 * no IOAPIC required. Vector must be an installed IDT gate.
 */
int apic_send_ipi(
    uint32_t apic_id,
    uint8_t vector
);

#endif