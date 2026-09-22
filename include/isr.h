#ifndef ISR_H
#define ISR_H

#include <stdint.h>

#include "context.h"
#include "scheduler.h"


/*
 * ============================================================
 * Interrupt frame
 * ============================================================
 *
 * The interrupt frame has exactly the same layout as
 * cpu_context_t.
 */

typedef cpu_context_t interrupt_frame_t;


/*
 * ============================================================
 * Interrupt helpers
 * ============================================================
 */

int interrupt_from_user(
    const interrupt_frame_t *frame
);


/*
 * ============================================================
 * CPU exception handler
 * ============================================================
 */

void isr_handler(
    interrupt_frame_t *frame
);


/*
 * ============================================================
 * Hardware IRQ handler
 * ============================================================
 *
 * Return ABI:
 *
 *     RAX = target context
 *     RDX = target CR3
 */

scheduler_switch_t irq_handler(
    interrupt_frame_t *frame
);

#endif