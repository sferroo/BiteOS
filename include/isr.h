#ifndef ISR_H
#define ISR_H

#include "context.h"
#include "scheduler.h"

typedef cpu_context_t interrupt_frame_t;

int interrupt_from_user(const interrupt_frame_t *frame);
void isr_handler(interrupt_frame_t *frame);
/* Returns a replacement IRQ frame in RAX, or zero. */
interrupt_frame_t *irq_handler(interrupt_frame_t *frame);

#endif
