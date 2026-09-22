#ifndef TSS_H
#define TSS_H

#include <stdint.h>

#define TSS_MAX_CPUS 64ULL

/*
 * ============================================================
 * BiteOS - x86_64 Task State Segment
 * ============================================================
 *
 * One TSS per logical CPU.
 *
 * RSP0:
 *     Kernel stack used when entering the kernel from CPL3.
 *
 * IST1:
 *     Double Fault
 *
 * IST2:
 *     NMI
 *
 * IST3:
 *     Machine Check
 *
 * IST4:
 *     Page Fault
 *
 * ============================================================
 */

typedef struct __attribute__((packed))
{
    uint32_t reserved0;

    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;

    uint64_t reserved1;

    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;

    uint64_t reserved2;

    uint16_t reserved3;
    uint16_t io_map_base;

} tss_t;


/*
 * ============================================================
 * IST indexes
 * ============================================================
 */

enum
{
    TSS_IST_DOUBLE_FAULT = 1,
    TSS_IST_NMI           = 2,
    TSS_IST_MACHINE_CHECK = 3,
    TSS_IST_PAGE_FAULT    = 4,
};


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

/*
 * Initialize TSS0 / BSP.
 */
void tss_init_bootstrap(void);


/*
 * Initialize TSS for a logical CPU.
 *
 * Must be called while interrupts are disabled
 * on the target CPU.
 */
int tss_init_cpu(uint64_t cpu_id);


/*
 * Return TSS for a logical CPU.
 */
const tss_t *tss_get_cpu(uint64_t cpu_id);


/*
 * Return current BSP TSS.
 *
 * Compatibility wrapper for existing code.
 */
const tss_t *tss_get(void);


/*
 * Update RSP0 for a CPU.
 */
void tss_set_rsp0_cpu(
    uint64_t cpu_id,
    uint64_t stack_top
);


/*
 * Compatibility wrapper.
 *
 * Updates CPU0 TSS.
 */
void tss_set_rsp0(
    uint64_t stack_top
);

#endif