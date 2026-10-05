
#include <stdint.h>

#include "apic.h"
#include "cpuid.h"
#include "serial.h"
#include "vmm.h"
#include "address_space.h"


/*
 * ============================================================
 * Global APIC state
 * ============================================================
 */

static apic_info_t apic_info;


/*
 * ============================================================
 * MSR access
 * ============================================================
 */

static uint64_t apic_read_msr(uint32_t msr)
{
    uint32_t low;
    uint32_t high;

    __asm__ __volatile__(
        "rdmsr"
        : "=a"(low),
          "=d"(high)
        : "c"(msr)
        : "memory"
    );

    return ((uint64_t)high << 32) | low;
}


static void apic_write_msr(
    uint32_t msr,
    uint64_t value
)
{
    uint32_t low =
        (uint32_t)value;

    uint32_t high =
        (uint32_t)(value >> 32);

    __asm__ __volatile__(
        "wrmsr"
        :
        : "c"(msr),
          "a"(low),
          "d"(high)
        : "memory"
    );
}


/*
 * ============================================================
 * CPUID APIC capability
 * ============================================================
 */

static int apic_supported(void)
{
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;

    cpuid(
        1,
        &eax,
        &ebx,
        &ecx,
        &edx
    );

    return
        (edx & (1U << APIC_CPUID_EDX_BIT)) != 0U;
}


/*
 * ============================================================
 * LAPIC MMIO address
 * ============================================================
 */

static volatile uint32_t *apic_register(
    uint32_t offset
)
{
    return
        (volatile uint32_t *)(uintptr_t)(
            LAPIC_VIRTUAL_BASE +
            (uint64_t)offset
        );
}


/*
 * ============================================================
 * LAPIC register access
 * ============================================================
 */

uint32_t apic_read(uint32_t offset)
{
    if (!apic_info.mmio_mapped)
    {
        return 0;
    }

    if (offset >= LAPIC_MMIO_SIZE)
    {
        return 0;
    }

    return *apic_register(offset);
}


void apic_write(
    uint32_t offset,
    uint32_t value
)
{
    if (!apic_info.mmio_mapped)
    {
        return;
    }

    if (offset >= LAPIC_MMIO_SIZE)
    {
        return;
    }

    *apic_register(offset) = value;
}


/*
 * ============================================================
 * APIC EOI
 * ============================================================
 */

void apic_eoi(void)
{
    apic_write(
        LAPIC_REG_EOI,
        0
    );
}


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

int apic_init(void)
{
    uint64_t msr;

    /*
     * --------------------------------------------------------
     * Reset state
     * --------------------------------------------------------
     */

    apic_info.base_physical = 0;
    apic_info.base_virtual = 0;

    apic_info.apic_id = 0;
    apic_info.version = 0;

    apic_info.supported = 0;
    apic_info.global_enabled = 0;
    apic_info.mmio_mapped = 0;

    apic_info.bsp = 0;
    apic_info.enabled = 0;
    apic_info.x2apic_enabled = 0;


    /*
     * --------------------------------------------------------
     * Capability
     * --------------------------------------------------------
     */

    if (!apic_supported())
    {
        serial_write_string(
            "[APIC] Local APIC unsupported\n"
        );

        return -1;
    }

    apic_info.supported = 1;


    /*
     * --------------------------------------------------------
     * IA32_APIC_BASE
     * --------------------------------------------------------
     */

    msr = apic_read_msr(
        APIC_MSR_BASE
    );

    apic_info.base_physical =
        msr & APIC_BASE_MASK;

    apic_info.bsp =
        (msr & APIC_MSR_BSP) != 0;

    apic_info.x2apic_enabled =
        (msr & APIC_MSR_X2APIC) != 0;


    /*
     * --------------------------------------------------------
     * x2APIC
     * --------------------------------------------------------
     */

    if (apic_info.x2apic_enabled)
    {
        serial_write_string(
            "[APIC] x2APIC currently enabled\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Validate physical base
     * --------------------------------------------------------
     */

    if (apic_info.base_physical == 0)
    {
        serial_write_string(
            "[APIC] invalid physical base\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Global APIC enable
     * --------------------------------------------------------
     */

    msr |= APIC_MSR_ENABLE;

    apic_write_msr(
        APIC_MSR_BASE,
        msr
    );


    /*
     * --------------------------------------------------------
     * Verify write
     * --------------------------------------------------------
     */

    msr = apic_read_msr(
        APIC_MSR_BASE
    );

    apic_info.base_physical =
        msr & APIC_BASE_MASK;

    apic_info.global_enabled =
        (msr & APIC_MSR_ENABLE) != 0;

    apic_info.x2apic_enabled =
        (msr & APIC_MSR_X2APIC) != 0;

    apic_info.bsp =
        (msr & APIC_MSR_BSP) != 0;


    if (!apic_info.global_enabled)
    {
        serial_write_string(
            "[APIC] global enable FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * x2APIC must remain disabled.
     * --------------------------------------------------------
     */

    if (apic_info.x2apic_enabled)
    {
        serial_write_string(
            "[APIC] x2APIC became enabled\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Validate CPUID state
     * --------------------------------------------------------
     */

    const cpuid_info_t *cpu =
        cpuid_get_info();

    if (cpu == 0)
    {
        serial_write_string(
            "[APIC] CPUID state unavailable\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Expected APIC ID
     * --------------------------------------------------------
     */

    apic_info.apic_id =
        cpu->initial_apic_id;


    /*
     * --------------------------------------------------------
     * MMIO is NOT mapped here.
     *
     * VMM is initialized later.
     * --------------------------------------------------------
     */

    apic_info.base_virtual =
        LAPIC_VIRTUAL_BASE;

    apic_info.mmio_mapped = 0;
    apic_info.enabled = 0;


    serial_write_string(
        "[APIC] global enable OK\n"
    );

    return 0;
}


/*
 * ============================================================
 * LAPIC MMIO initialization
 * ============================================================
 */

int apic_mmio_init(void)
{
    uint64_t physical;
    uint64_t flags;

    /*
     * --------------------------------------------------------
     * Preconditions
     * --------------------------------------------------------
     */

    if (!apic_info.supported)
    {
        serial_write_string(
            "[APIC] MMIO init FAILED: unsupported\n"
        );

        return -1;
    }

    if (!apic_info.global_enabled)
    {
        serial_write_string(
            "[APIC] MMIO init FAILED: APIC disabled\n"
        );

        return -1;
    }

    if (apic_info.x2apic_enabled)
    {
        serial_write_string(
            "[APIC] MMIO init FAILED: x2APIC active\n"
        );

        return -1;
    }

    if (apic_info.mmio_mapped)
    {
        return 0;
    }


    /*
     * --------------------------------------------------------
     * Physical LAPIC base
     * --------------------------------------------------------
     */

    physical =
        apic_info.base_physical;


    /*
     * --------------------------------------------------------
     * LAPIC MMIO:
     *
     *   PRESENT
     *   WRITABLE
     *   CACHE DISABLED
     *
     * vmm_map_page_in_space() adds PRESENT.
     * --------------------------------------------------------
     */

    flags =
        VMM_PAGE_WRITABLE |
        VMM_PAGE_PCD;


    /*
     * --------------------------------------------------------
     * Create kernel-global mapping.
     * --------------------------------------------------------
     */

    if (vmm_map_kernel_page(
            LAPIC_VIRTUAL_BASE,
            physical,
            flags
        ) != 0)
    {
        serial_write_string(
            "[APIC] LAPIC MMIO mapping FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Verify virtual -> physical translation.
     * --------------------------------------------------------
     */

    uint64_t translated =
        vmm_virt_to_phys(
            LAPIC_VIRTUAL_BASE
        );

    if (translated != physical)
    {
        serial_write_string(
            "[APIC] LAPIC MMIO translation FAILED\n"
        );

        vmm_unmap_kernel_page(
            LAPIC_VIRTUAL_BASE
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Share mapping with existing address spaces.
     * --------------------------------------------------------
     */

    if (address_space_share_kernel_mapping(
            LAPIC_VIRTUAL_BASE
        ) != 0)
    {
        serial_write_string(
            "[APIC] LAPIC MMIO sharing FAILED\n"
        );

        vmm_unmap_kernel_page(
            LAPIC_VIRTUAL_BASE
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Mapping is now valid.
     * --------------------------------------------------------
     */

    apic_info.base_virtual =
        LAPIC_VIRTUAL_BASE;

    apic_info.mmio_mapped = 1;


    serial_write_string(
        "[APIC] LAPIC MMIO mapped\n"
    );

    return 0;
}


/*
 * ============================================================
 * Accessor
 * ============================================================
 */

const apic_info_t *apic_get_info(void)
{
    return &apic_info;
}


/*
 * ============================================================
 * Hardware / MSR self-test
 * ============================================================
 */

int apic_self_test(void)
{
    const apic_info_t *info =
        apic_get_info();

    serial_write_string(
        "[APIC] self-test start\n"
    );


    if (info == 0)
    {
        serial_write_string(
            "[APIC] FAILED: no state\n"
        );

        return -1;
    }


    if (!info->supported)
    {
        serial_write_string(
            "[APIC] FAILED: unsupported\n"
        );

        return -1;
    }


    if (info->base_physical == 0)
    {
        serial_write_string(
            "[APIC] FAILED: invalid physical base\n"
        );

        return -1;
    }


    if (!info->global_enabled)
    {
        serial_write_string(
            "[APIC] FAILED: global APIC disabled\n"
        );

        return -1;
    }


    if (info->x2apic_enabled)
    {
        serial_write_string(
            "[APIC] FAILED: x2APIC active\n"
        );

        return -1;
    }


    serial_write_string(
        "[APIC] self-test PASS\n"
    );

    return 0;
}


/*
 * ============================================================
 * LAPIC MMIO self-test
 * ============================================================
 */

int apic_mmio_self_test(void)
{
    const apic_info_t *info =
        apic_get_info();

    serial_write_string(
        "[APIC] MMIO self-test start\n"
    );


    /*
     * --------------------------------------------------------
     * State
     * --------------------------------------------------------
     */

    if (info == 0)
    {
        serial_write_string(
            "[APIC] MMIO FAILED: no state\n"
        );

        return -1;
    }


    if (!info->mmio_mapped)
    {
        serial_write_string(
            "[APIC] MMIO FAILED: mapping inactive\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Translation
     * --------------------------------------------------------
     */

    uint64_t translated =
        vmm_virt_to_phys(
            LAPIC_VIRTUAL_BASE
        );

    if (translated != info->base_physical)
    {
        serial_write_string(
            "[APIC] MMIO FAILED: bad translation\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * LAPIC ID
     * --------------------------------------------------------
     */

    uint32_t id_register =
        apic_read(
            LAPIC_REG_ID
        );

    uint32_t mmio_apic_id =
        id_register >> 24;


    if (mmio_apic_id != info->apic_id)
    {
        serial_write_string(
            "[APIC] MMIO FAILED: APIC ID mismatch\n"
        );

        return -1;
    }

    apic_info.apic_id =
        mmio_apic_id;


    /*
     * --------------------------------------------------------
     * LAPIC version
     * --------------------------------------------------------
     */

    uint32_t version_register =
        apic_read(
            LAPIC_REG_VERSION
        );

    uint32_t version =
        version_register & 0xFFU;


    if (version == 0)
    {
        serial_write_string(
            "[APIC] MMIO FAILED: invalid version\n"
        );

        return -1;
    }

    apic_info.version =
        version;


    /*
     * --------------------------------------------------------
     * Spurious Interrupt Vector Register
     * --------------------------------------------------------
     */

    uint32_t svr =
        LAPIC_SPURIOUS_VECTOR |
        LAPIC_SVR_ENABLE;


    apic_write(
        LAPIC_REG_SVR,
        svr
    );


    /*
     * --------------------------------------------------------
     * Verify SVR.
     * --------------------------------------------------------
     */

    uint32_t svr_read =
        apic_read(
            LAPIC_REG_SVR
        );


    if ((svr_read & 0xFFU) !=
        LAPIC_SPURIOUS_VECTOR)
    {
        serial_write_string(
            "[APIC] MMIO FAILED: SVR vector mismatch\n"
        );

        return -1;
    }


    if ((svr_read & LAPIC_SVR_ENABLE) == 0)
    {
        serial_write_string(
            "[APIC] MMIO FAILED: SVR disabled\n"
        );

        return -1;
    }


    apic_info.enabled = 1;


    serial_write_string(
        "[APIC] MMIO self-test PASS\n"
    );

    return 0;
}


/*
 * ============================================================
 * LAPIC ICR
 * ============================================================
 *
 * ICR = Interrupt Command Register.
 *
 * Used for:
 *
 *   - INIT IPI
 *   - SIPI
 *   - future inter-processor interrupts
 *
 * ============================================================
 */


/*
 * Wait until the ICR is no longer pending.
 */
int apic_wait_icr_idle(void)
{
    if (!apic_info.mmio_mapped)
    {
        return -1;
    }

    while ((apic_read(LAPIC_REG_ICR_LOW) &
            LAPIC_ICR_DELIVERY_PENDING) != 0U)
    {
        __asm__ __volatile__("pause");
    }

    return 0;
}


/*
 * ============================================================
 * Send INIT IPI
 * ============================================================
 *
 * Sequence:
 *
 *     INIT ASSERT
 *     INIT DEASSERT
 *
 * Destination:
 *
 *     physical APIC ID
 *
 * ============================================================
 */

int apic_send_init(uint32_t apic_id)
{
    if (!apic_info.mmio_mapped)
    {
        return -1;
    }

    /*
     * Never send INIT to ourselves.
     */
    if (apic_id == apic_info.apic_id)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * Wait for previous IPI.
     * --------------------------------------------------------
     */

    if (apic_wait_icr_idle() != 0)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * Select physical destination.
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_ICR_HIGH,
        apic_id << 24
    );


    /*
     * --------------------------------------------------------
     * INIT ASSERT.
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_ICR_LOW,
        LAPIC_ICR_DELIVERY_INIT |
        LAPIC_ICR_LEVEL_ASSERT |
        LAPIC_ICR_TRIGGER_LEVEL |
        LAPIC_ICR_DEST_PHYSICAL
    );


    if (apic_wait_icr_idle() != 0)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * INIT DEASSERT.
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_ICR_HIGH,
        apic_id << 24
    );

    apic_write(
        LAPIC_REG_ICR_LOW,
        LAPIC_ICR_DELIVERY_INIT |
        LAPIC_ICR_DEST_PHYSICAL
    );


    return apic_wait_icr_idle();
}


/*
 * ============================================================
 * Send SIPI
 * ============================================================
 *
 * SIPI vector:
 *
 *     physical_address = vector * 0x1000
 *
 * Therefore:
 *
 *     vector = 0x08
 *
 * gives:
 *
 *     physical address = 0x8000
 *
 * ============================================================
 */

int apic_send_sipi(
    uint32_t apic_id,
    uint8_t vector
)
{
    if (!apic_info.mmio_mapped)
    {
        return -1;
    }


    /*
     * Never send SIPI to ourselves.
     */
    if (apic_id == apic_info.apic_id)
    {
        return -1;
    }


    /*
     * Vector zero is reserved for our implementation.
     */
    if (vector == 0U)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * Wait for previous IPI.
     * --------------------------------------------------------
     */

    if (apic_wait_icr_idle() != 0)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * Select physical destination.
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_ICR_HIGH,
        apic_id << 24
    );


    /*
     * --------------------------------------------------------
     * STARTUP IPI.
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_ICR_LOW,
        LAPIC_ICR_DELIVERY_STARTUP |
        (uint32_t)vector
    );


    return apic_wait_icr_idle();
}


/*
 * ============================================================
 * AP startup
 * ============================================================
 *
 * Complete:
 *
 *     INIT
 *       ↓
 *     SIPI
 *       ↓
 *     SIPI
 *
 * The startup trampoline is responsible for:
 *
 *     real mode
 *         ↓
 *     protected mode
 *         ↓
 *     long mode
 *         ↓
 *     AP C entry point
 *
 * ============================================================
 */

/*
 * ============================================================
 * Send Fixed IPI
 * ============================================================
 *
 * Edge-triggered Fixed delivery to a physical APIC ID.
 *
 * Used by TLB shootdown (vector 49). Same ICR MMIO path as
 * INIT/SIPI — no IOAPIC.
 *
 * ============================================================
 */

int apic_send_ipi(
    uint32_t apic_id,
    uint8_t vector
)
{
    uint32_t local_apic_id;

    if (!apic_info.mmio_mapped)
    {
        return -1;
    }

    /*
     * Never Fixed-IPI the Local APIC of THIS CPU.
     * apic_info.apic_id is BSP-centric; read the CPU-local ID.
     */
    local_apic_id =
        apic_read(LAPIC_REG_ID) >> 24;

    if (apic_id == local_apic_id)
    {
        return -1;
    }

    /*
     * Vectors 0..31 are exceptions; reject them.
     */
    if (vector < 32U)
    {
        return -1;
    }

    if (apic_wait_icr_idle() != 0)
    {
        return -1;
    }

    apic_write(
        LAPIC_REG_ICR_HIGH,
        apic_id << 24
    );

    apic_write(
        LAPIC_REG_ICR_LOW,
        LAPIC_ICR_DELIVERY_FIXED |
        LAPIC_ICR_DEST_PHYSICAL |
        (uint32_t)vector
    );

    return apic_wait_icr_idle();
}


int ap_start_cpu(
    uint32_t apic_id,
    uint8_t vector
)
{
    /*
     * --------------------------------------------------------
     * INIT
     * --------------------------------------------------------
     */

    if (apic_send_init(apic_id) != 0)
    {
        serial_write_string(
            "[APIC] INIT IPI FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Delay after INIT.
     * --------------------------------------------------------
     *
     * Temporary conservative delay.
     *
     * This will later be replaced by the calibrated
     * SMP/TSC timing primitive.
     * --------------------------------------------------------
     */

    for (volatile uint32_t i = 0;
         i < 100000U;
         ++i)
    {
        __asm__ __volatile__("pause");
    }


    /*
     * --------------------------------------------------------
     * First SIPI
     * --------------------------------------------------------
     */

    if (apic_send_sipi(
            apic_id,
            vector
        ) != 0)
    {
        serial_write_string(
            "[APIC] first SIPI FAILED\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Short delay before second SIPI.
     * --------------------------------------------------------
     */

    for (volatile uint32_t i = 0;
         i < 100000U;
         ++i)
    {
        __asm__ __volatile__("pause");
    }


    /*
     * --------------------------------------------------------
     * Second SIPI
     * --------------------------------------------------------
     */

    if (apic_send_sipi(
            apic_id,
            vector
        ) != 0)
    {
        serial_write_string(
            "[APIC] second SIPI FAILED\n"
        );

        return -1;
    }


    return 0;
}


/*
 * ============================================================
 * Local LAPIC interrupt enable
 * ============================================================
 *
 * The APIC MSR is globally enabled during BSP initialization,
 * but every Local APIC still needs its local SVR enable state.
 *
 * This function is intentionally CPU-local:
 *
 *   - it does not modify apic_info.apic_id
 *   - it does not modify the global APIC state
 *   - it only enables interrupt delivery on the Local APIC
 *     executing this code
 *
 * This is required before STI + LAPIC timer operation on an AP.
 *
 * ============================================================
 */

int apic_local_enable(void)
{
    if (!apic_info.mmio_mapped)
    {
        serial_write_string(
            "[APIC] local enable FAILED: MMIO inactive\n"
        );

        return -1;
    }

    uint32_t svr =
        LAPIC_SPURIOUS_VECTOR |
        LAPIC_SVR_ENABLE;

    apic_write(
        LAPIC_REG_SVR,
        svr
    );

    uint32_t svr_read =
        apic_read(
            LAPIC_REG_SVR
        );

    if ((svr_read & 0xFFU) !=
        LAPIC_SPURIOUS_VECTOR)
    {
        serial_write_string(
            "[APIC] local enable FAILED: SVR vector\n"
        );

        return -1;
    }

    if ((svr_read & LAPIC_SVR_ENABLE) == 0U)
    {
        serial_write_string(
            "[APIC] local enable FAILED: SVR disabled\n"
        );

        return -1;
    }

    apic_info.enabled = 1;

    return 0;
}


/*
 * ============================================================
 * LAPIC Timer stop
 * ============================================================
 */

void apic_timer_stop(void)
{
    if (!apic_info.mmio_mapped)
    {
        return;
    }

    /*
     * Mask timer interrupt.
     */

    apic_write(
        LAPIC_REG_LVT_TIMER,
        LAPIC_TIMER_MASKED
    );


    /*
     * Stop countdown.
     */

    apic_write(
        LAPIC_REG_TIMER_INIT,
        0
    );
}


/*
 * ============================================================
 * LAPIC Timer start
 * ============================================================
 */

void apic_timer_start(
    uint32_t initial_count
)
{
    if (!apic_info.mmio_mapped)
    {
        return;
    }

    if (initial_count == 0)
    {
        return;
    }


    /*
     * --------------------------------------------------------
     * Stop timer before reconfiguration.
     * --------------------------------------------------------
     */

    apic_timer_stop();


    /*
     * --------------------------------------------------------
     * Configure divide value.
     *
     * /16
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_TIMER_DIV,
        LAPIC_TIMER_DIVIDE_16
    );


    /*
     * --------------------------------------------------------
     * Configure LVT Timer.
     *
     * vector = 48
     * periodic mode
     * unmasked
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_LVT_TIMER,
        LAPIC_TIMER_VECTOR |
        LAPIC_TIMER_PERIODIC
    );


    /*
     * --------------------------------------------------------
     * Load initial count LAST.
     *
     * Writing Initial Count starts the countdown.
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_TIMER_INIT,
        initial_count
    );
}


/*
 * ============================================================
 * LAPIC Timer current count
 * ============================================================
 */

uint32_t apic_timer_current_count(void)
{
    if (!apic_info.mmio_mapped)
    {
        return 0;
    }

    return apic_read(
        LAPIC_REG_TIMER_CUR
    );
}


/*
 * ============================================================
 * LAPIC Timer register self-test
 * ============================================================
 *
 * This does NOT wait for an interrupt.
 *
 * It verifies:
 *
 *   - timer register access
 *   - divide configuration
 *   - LVT vector
 *   - periodic bit
 *   - initial countdown
 *
 * The actual interrupt path is tested by
 * lapic_timer_handler().
 *
 * ============================================================
 */

int apic_timer_self_test(void)
{
    uint32_t lvt;
    uint32_t divide;
    uint32_t initial;
    uint32_t current;


    serial_write_string(
        "[LAPIC-TIMER] register self-test start\n"
    );


    if (!apic_info.mmio_mapped)
    {
        serial_write_string(
            "[LAPIC-TIMER] FAILED: MMIO inactive\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Stop before test.
     * --------------------------------------------------------
     */

    apic_timer_stop();


    /*
     * --------------------------------------------------------
     * Configure divide.
     * --------------------------------------------------------
     */

    apic_write(
        LAPIC_REG_TIMER_DIV,
        LAPIC_TIMER_DIVIDE_16
    );

    divide =
        apic_read(
            LAPIC_REG_TIMER_DIV
        );


    if ((divide & 0xFU) !=
        LAPIC_TIMER_DIVIDE_16)
    {
        serial_write_string(
            "[LAPIC-TIMER] FAILED: divide\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Configure LVT.
     * --------------------------------------------------------
     */

    lvt =
        LAPIC_TIMER_VECTOR |
        LAPIC_TIMER_PERIODIC;

    apic_write(
        LAPIC_REG_LVT_TIMER,
        lvt
    );


    uint32_t lvt_read =
        apic_read(
            LAPIC_REG_LVT_TIMER
        );


    if ((lvt_read & 0xFFU) !=
        LAPIC_TIMER_VECTOR)
    {
        serial_write_string(
            "[LAPIC-TIMER] FAILED: vector\n"
        );

        return -1;
    }


    if ((lvt_read & LAPIC_TIMER_PERIODIC) == 0)
    {
        serial_write_string(
            "[LAPIC-TIMER] FAILED: periodic mode\n"
        );

        return -1;
    }


    if ((lvt_read & LAPIC_TIMER_MASKED) != 0)
    {
        serial_write_string(
            "[LAPIC-TIMER] FAILED: timer masked\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Initial count.
     * --------------------------------------------------------
     */

    initial =
        LAPIC_TIMER_TEST_COUNT;

    apic_write(
        LAPIC_REG_TIMER_INIT,
        initial
    );


    /*
     * --------------------------------------------------------
     * Verify countdown has started.
     * --------------------------------------------------------
     */

    current =
        apic_timer_current_count();


    if (current == 0)
    {
        serial_write_string(
            "[LAPIC-TIMER] FAILED: countdown did not start\n"
        );

        apic_timer_stop();

        return -1;
    }


    if (current >= initial)
    {
        serial_write_string(
            "[LAPIC-TIMER] FAILED: countdown not decreasing\n"
        );

        apic_timer_stop();

        return -1;
    }


    serial_write_string(
        "[LAPIC-TIMER] register self-test PASS\n"
    );


    /*
     * --------------------------------------------------------
     * Stop after register validation.
     *
     * Register validation must not leave an asynchronous
     * interrupt source running behind the caller.
     *
     * The actual timer is started explicitly after STI by
     * kernel_main(), immediately before the IRQ-path test.
     * --------------------------------------------------------
     */

    apic_timer_stop();

    return 0;
}
