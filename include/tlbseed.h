#ifndef TLBSEED_H
#define TLBSEED_H

#include <stdint.h>

#include "biteos_config.h"
#include "tlbseed_cfg.h"

#if BITEOS_SELFTEST

/*
 * Per-CPU count of TLB shootdown IPI deliveries (vec 49).
 * Indexed by logical CPU id.
 */
extern volatile uint64_t tlbseed_ipi_rx[64];

/*
 * Called from ap_entry() after STI + cpu_enable_tlb_ipi().
 * Only CPU1 participates; others return immediately.
 */
void tlbseed_ap_hook(void);

/*
 * BSP cross-CPU stale-TLB self-test. Call after smp_scheduler_set_ready()
 * so CPU1 has interrupts and accepts_tlb_ipi published.
 */
void tlbseed_bsp_run(void);

#else /* !BITEOS_SELFTEST */

static inline void tlbseed_ap_hook(void)
{
}

static inline void tlbseed_bsp_run(void)
{
}

#endif /* BITEOS_SELFTEST */

#endif /* TLBSEED_H */
