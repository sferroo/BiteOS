#ifndef IDT_H
#define IDT_H

#include <stdint.h>

#define IDT_MAX_CPUS 64ULL

#define IDT_ENTRIES 256U

#define IDT_VECTOR_LAPIC_TIMER 48U

/*
 * Inter-CPU TLB shootdown (LAPIC Fixed IPI).
 * Closes the 5fa6a55 local-only invlpg residual.
 */
#define IDT_VECTOR_TLB_SHOOTDOWN 49U

/*
 * Inter-CPU Reschedule (LAPIC Fixed IPI).
 * Vector 50 triggers remote rescheduling without reusing TLB shootdown vector 49.
 */
#define IDT_VECTOR_RESCHEDULE 50U


/*
 * Initialize BSP IDT.
 */
void idt_init(void);


/*
 * Initialize IDT for a logical CPU.
 *
 * Must execute on the target CPU.
 */
int idt_init_cpu(
    uint64_t cpu_id
);


/*
 * Return IDT base for a CPU.
 */
uint64_t idt_get_base(
    uint64_t cpu_id
);

#endif