#include "tss.h"

#include <stdint.h>

#include "serial.h"


/*
 * ============================================================
 * Configuration
 * ============================================================
 */

#define TSS_STACK_SIZE (16ULL * 1024ULL)


/*
 * ============================================================
 * Per-CPU TSS state
 * ============================================================
 *
 * Static allocation is intentional at this stage.
 *
 * TSS/GDT initialization happens before the general allocator
 * is available, so these structures must not depend on heap/PMM.
 *
 * ============================================================
 */

static tss_t tss_table[TSS_MAX_CPUS]
    __attribute__((aligned(16)));


/*
 * Emergency IST stacks.
 *
 * Five stacks per CPU:
 *
 *     RSP0
 *     IST1
 *     IST2
 *     IST3
 *     IST4
 *
 * They are deliberately separate.
 */

static uint8_t rsp0_stacks[TSS_MAX_CPUS][TSS_STACK_SIZE]
    __attribute__((aligned(16)));

static uint8_t double_fault_stacks[TSS_MAX_CPUS][TSS_STACK_SIZE]
    __attribute__((aligned(16)));

static uint8_t nmi_stacks[TSS_MAX_CPUS][TSS_STACK_SIZE]
    __attribute__((aligned(16)));

static uint8_t machine_check_stacks[TSS_MAX_CPUS][TSS_STACK_SIZE]
    __attribute__((aligned(16)));

static uint8_t page_fault_stacks[TSS_MAX_CPUS][TSS_STACK_SIZE]
    __attribute__((aligned(16)));


/*
 * ============================================================
 * Stack helper
 * ============================================================
 */

static uint64_t stack_top(
    uint8_t *stack
)
{
    return (uint64_t)(
        stack + TSS_STACK_SIZE
    );
}


/*
 * ============================================================
 * TSS initialization
 * ============================================================
 */

int tss_init_cpu(
    uint64_t cpu_id
)
{
    if (cpu_id >= TSS_MAX_CPUS)
    {
        return -1;
    }


    tss_t *tss =
        &tss_table[cpu_id];


    /*
     * Start from a completely deterministic state.
     */

    *tss = (tss_t){0};


    /*
     * RSP0.
     *
     * The scheduler will later replace this with the
     * kernel stack belonging to the currently running thread.
     */

    tss->rsp0 =
        stack_top(
            rsp0_stacks[cpu_id]
        );


    /*
     * IST1 - Double Fault.
     */

    tss->ist1 =
        stack_top(
            double_fault_stacks[cpu_id]
        );


    /*
     * IST2 - NMI.
     */

    tss->ist2 =
        stack_top(
            nmi_stacks[cpu_id]
        );


    /*
     * IST3 - Machine Check.
     */

    tss->ist3 =
        stack_top(
            machine_check_stacks[cpu_id]
        );


    /*
     * IST4 - Page Fault.
     */

    tss->ist4 =
        stack_top(
            page_fault_stacks[cpu_id]
        );


    /*
     * No I/O bitmap is present.
     *
     * Setting the base exactly at the TSS end makes any CPL3
     * I/O permission lookup fall outside the TSS limit.
     */

    tss->io_map_base =
        (uint16_t)sizeof(tss_t);


    return 0;
}


/*
 * ============================================================
 * Bootstrap CPU
 * ============================================================
 */

void tss_init_bootstrap(void)
{
    (void)tss_init_cpu(0);
}


/*
 * ============================================================
 * TSS lookup
 * ============================================================
 */

const tss_t *tss_get_cpu(
    uint64_t cpu_id
)
{
    if (cpu_id >= TSS_MAX_CPUS)
    {
        return 0;
    }

    return &tss_table[cpu_id];
}


/*
 * ============================================================
 * BSP compatibility lookup
 * ============================================================
 */

const tss_t *tss_get(void)
{
    return tss_get_cpu(0);
}


/*
 * ============================================================
 * RSP0
 * ============================================================
 */

void tss_set_rsp0_cpu(
    uint64_t cpu_id,
    uint64_t stack_top_address
)
{
    if (cpu_id >= TSS_MAX_CPUS)
    {
        return;
    }


    tss_table[cpu_id].rsp0 =
        stack_top_address;
}


/*
 * ============================================================
 * BSP compatibility wrapper
 * ============================================================
 */

void tss_set_rsp0(
    uint64_t stack_top_address
)
{
    tss_set_rsp0_cpu(
        0,
        stack_top_address
    );
}