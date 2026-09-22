#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>


/*
 * ============================================================
 * BiteOS Timer
 * ============================================================
 *
 * Legacy PIT timer remains available.
 *
 * LAPIC Timer is currently a parallel timer source used for
 * bring-up and validation.
 *
 * Scheduler migration will happen later.
 * ============================================================
 */


/*
 * ============================================================
 * PIT
 * ============================================================
 */

void timer_init(
    uint32_t *frequency
);

void timer_handler(void);

uint64_t timer_ticks(void);


/*
 * ============================================================
 * LAPIC Timer
 * ============================================================
 */

void lapic_timer_init(void);

void lapic_timer_handler(void);

uint64_t lapic_timer_ticks(void);

int lapic_timer_irq_self_test(void);

void lapic_timer_reset_ticks(void);

int lapic_timer_irq_received(void);

#endif