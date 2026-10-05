#ifndef TLB_H
#define TLB_H

#include <stdint.h>

#include "context.h"


/*
 * ============================================================
 * Inter-CPU TLB shootdown
 * ============================================================
 *
 * Closes the 5fa6a55 residual: kernel higher-half (and any
 * other) PTE invalidation must flush remote TLBs before the
 * backing page may be reused.
 *
 * Mechanism:
 *
 *     - page-granular INVLPG via LAPIC Fixed IPI
 *     - vector IDT_VECTOR_TLB_SHOOTDOWN (49)
 *     - ACK counter; initiator waits before returning
 *     - LAPIC-only (no IOAPIC); same ICR path as INIT/SIPI
 *
 * Callers must NOT hold vmm_lock (or any irqsave lock that a
 * remote CPU might be spinning on) across tlb_shootdown_page().
 *
 * ============================================================
 */


/*
 * Invalidate VA on this CPU and every other online CPU.
 * Waits for remote ACK before returning.
 */
void tlb_shootdown_page(
    uint64_t virtual_address
);


/*
 * Fixed-IPI handler (vector 49). Invoked from isr_stubs.asm.
 * Must not take locks.
 */
void tlb_shootdown_interrupt(
    cpu_context_t *frame
);


#endif
