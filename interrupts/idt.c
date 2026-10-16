#include "idt.h"
#include "tss.h"
#include "syscall.h"

#include <stdint.h>


/*
 * ============================================================
 * IDT structures
 * ============================================================
 */

struct idt_entry
{
    uint16_t offset_low;
    uint16_t selector;

    uint8_t ist;
    uint8_t type_attr;

    uint16_t offset_mid;
    uint32_t offset_high;

    uint32_t zero;

} __attribute__((packed));


struct idt_ptr
{
    uint16_t limit;
    uint64_t base;

} __attribute__((packed));


/*
 * ============================================================
 * External loader
 * ============================================================
 */

extern void idt_flush(
    uint64_t idt_ptr_addr
);


/*
 * ============================================================
 * Gate configuration
 * ============================================================
 */

#define KERNEL_CODE_SELECTOR    0x08
#define GATE_PRESENT_INT64      0x8E
#define GATE_PRESENT_INT64_USER 0xEE


/*
 * ============================================================
 * Exception handlers
 * ============================================================
 */

extern void isr0();
extern void isr1();
extern void isr2();
extern void isr3();
extern void isr4();
extern void isr5();
extern void isr6();
extern void isr7();
extern void isr8();
extern void isr9();
extern void isr10();
extern void isr11();
extern void isr12();
extern void isr13();
extern void isr14();
extern void isr15();
extern void isr16();
extern void isr17();
extern void isr18();
extern void isr19();
extern void isr20();
extern void isr21();
extern void isr22();
extern void isr23();
extern void isr24();
extern void isr25();
extern void isr26();
extern void isr27();
extern void isr28();
extern void isr29();
extern void isr30();
extern void isr31();


/*
 * ============================================================
 * PIC IRQ handlers
 * ============================================================
 */

extern void irq0();
extern void irq1();
extern void irq2();
extern void irq3();
extern void irq4();
extern void irq5();
extern void irq6();
extern void irq7();
extern void irq8();
extern void irq9();
extern void irq10();
extern void irq11();
extern void irq12();
extern void irq13();
extern void irq14();
extern void irq15();


/*
 * ============================================================
 * LAPIC timer
 * ============================================================
 */

extern void lapic_timer_irq();

extern void tlb_shootdown_irq(void);

extern void reschedule_irq(void);

/*
 * Syscall handler (Vector 0x80)
 */
extern void isr128(void);



/*
 * ============================================================
 * Per-CPU IDT
 * ============================================================
 */

static struct idt_entry idt_table[IDT_MAX_CPUS][IDT_ENTRIES]
    __attribute__((aligned(16)));

static struct idt_ptr idt_ptr_table[IDT_MAX_CPUS]
    __attribute__((aligned(16)));


/*
 * ============================================================
 * Set gate
 * ============================================================
 */

static void idt_set_gate(
    struct idt_entry *idt,
    uint8_t vector,
    uint64_t handler,
    uint16_t selector,
    uint8_t ist,
    uint8_t type_attr
)
{
    idt[vector].offset_low =
        (uint16_t)(handler & 0xFFFFULL);

    idt[vector].offset_mid =
        (uint16_t)(
            (handler >> 16) &
            0xFFFFULL
        );

    idt[vector].offset_high =
        (uint32_t)(
            (handler >> 32) &
            0xFFFFFFFFULL
        );

    idt[vector].selector =
        selector;

    idt[vector].ist =
        ist & 0x7U;

    idt[vector].type_attr =
        type_attr;

    idt[vector].zero = 0;
}


/*
 * ============================================================
 * Initialize CPU IDT
 * ============================================================
 */

int idt_init_cpu(
    uint64_t cpu_id
)
{
    if (cpu_id >= IDT_MAX_CPUS)
    {
        return -1;
    }


    struct idt_entry *idt =
        idt_table[cpu_id];


    /*
     * Clear the whole IDT.
     */

    for (uint64_t i = 0;
         i < IDT_ENTRIES;
         i++)
    {
        idt_set_gate(
            idt,
            (uint8_t)i,
            0,
            0,
            0,
            0
        );
    }


    /*
     * ========================================================
     * Exceptions
     * ========================================================
     */

    idt_set_gate(idt, 0,  (uint64_t)isr0,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 1,  (uint64_t)isr1,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);

    idt_set_gate(
        idt,
        2,
        (uint64_t)isr2,
        KERNEL_CODE_SELECTOR,
        TSS_IST_NMI,
        GATE_PRESENT_INT64
    );

    idt_set_gate(idt, 3,  (uint64_t)isr3,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 4,  (uint64_t)isr4,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 5,  (uint64_t)isr5,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 6,  (uint64_t)isr6,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 7,  (uint64_t)isr7,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);

    idt_set_gate(
        idt,
        8,
        (uint64_t)isr8,
        KERNEL_CODE_SELECTOR,
        TSS_IST_DOUBLE_FAULT,
        GATE_PRESENT_INT64
    );

    idt_set_gate(idt, 9,  (uint64_t)isr9, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 10, (uint64_t)isr10, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 11, (uint64_t)isr11, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 12, (uint64_t)isr12, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 13, (uint64_t)isr13, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);

    idt_set_gate(
        idt,
        14,
        (uint64_t)isr14,
        KERNEL_CODE_SELECTOR,
        TSS_IST_PAGE_FAULT,
        GATE_PRESENT_INT64
    );

    idt_set_gate(idt, 15, (uint64_t)isr15, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 16, (uint64_t)isr16, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 17, (uint64_t)isr17, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);

    idt_set_gate(
        idt,
        18,
        (uint64_t)isr18,
        KERNEL_CODE_SELECTOR,
        TSS_IST_MACHINE_CHECK,
        GATE_PRESENT_INT64
    );

    idt_set_gate(idt, 19, (uint64_t)isr19, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 20, (uint64_t)isr20, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 21, (uint64_t)isr21, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 22, (uint64_t)isr22, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 23, (uint64_t)isr23, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 24, (uint64_t)isr24, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 25, (uint64_t)isr25, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 26, (uint64_t)isr26, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 27, (uint64_t)isr27, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 28, (uint64_t)isr28, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 29, (uint64_t)isr29, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 30, (uint64_t)isr30, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 31, (uint64_t)isr31, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);


    /*
     * ========================================================
     * PIC IRQs
     * ========================================================
     */

    idt_set_gate(idt, 32, (uint64_t)irq0,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 33, (uint64_t)irq1,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 34, (uint64_t)irq2,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 35, (uint64_t)irq3,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 36, (uint64_t)irq4,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 37, (uint64_t)irq5,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 38, (uint64_t)irq6,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 39, (uint64_t)irq7,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 40, (uint64_t)irq8,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 41, (uint64_t)irq9,  KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 42, (uint64_t)irq10, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 43, (uint64_t)irq11, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 44, (uint64_t)irq12, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 45, (uint64_t)irq13, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 46, (uint64_t)irq14, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);
    idt_set_gate(idt, 47, (uint64_t)irq15, KERNEL_CODE_SELECTOR, 0, GATE_PRESENT_INT64);


    /*
     * ========================================================
     * LAPIC Timer
     * ========================================================
     */

    idt_set_gate(
        idt,
        IDT_VECTOR_LAPIC_TIMER,
        (uint64_t)lapic_timer_irq,
        KERNEL_CODE_SELECTOR,
        0,
        GATE_PRESENT_INT64
    );


    /*
     * ========================================================
     * TLB shootdown IPI (vector 49)
     * ========================================================
     */

    idt_set_gate(
        idt,
        IDT_VECTOR_TLB_SHOOTDOWN,
        (uint64_t)tlb_shootdown_irq,
        KERNEL_CODE_SELECTOR,
        0,
        GATE_PRESENT_INT64
    );


    /*
     * ========================================================
     * Reschedule IPI (vector 50)
     * ========================================================
     */

    idt_set_gate(
        idt,
        IDT_VECTOR_RESCHEDULE,
        (uint64_t)reschedule_irq,
        KERNEL_CODE_SELECTOR,
        0,
        GATE_PRESENT_INT64
    );


    /*
     * ========================================================
     * Syscall Gate (Vector 0x80 / 128) - Callable from Ring 3
     * ========================================================
     */

    idt_set_gate(
        idt,
        SYSCALL_VECTOR,
        (uint64_t)isr128,
        KERNEL_CODE_SELECTOR,
        0,
        GATE_PRESENT_INT64_USER
    );



    /*
     * ========================================================
     * Load IDT on THIS CPU
     * ========================================================
     */

    idt_ptr_table[cpu_id].limit =
        (uint16_t)(
            sizeof(idt_table[cpu_id]) - 1U
        );

    idt_ptr_table[cpu_id].base =
        (uint64_t)idt;


    idt_flush(
        (uint64_t)&idt_ptr_table[cpu_id]
    );


    return 0;
}


/*
 * ============================================================
 * BSP wrapper
 * ============================================================
 */

void idt_init(void)
{
    (void)idt_init_cpu(0);
}


/*
 * ============================================================
 * IDT base
 * ============================================================
 */

uint64_t idt_get_base(
    uint64_t cpu_id
)
{
    if (cpu_id >= IDT_MAX_CPUS)
    {
        return 0;
    }

    return idt_ptr_table[cpu_id].base;
}