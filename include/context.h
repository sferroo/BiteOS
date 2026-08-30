#ifndef CONTEXT_H
#define CONTEXT_H

#include <stdint.h>


/*
 * ============================================================
 * Segment selectors
 * ============================================================
 */

#define CONTEXT_KERNEL_CS 0x08ULL
#define CONTEXT_KERNEL_SS 0x10ULL

#define CONTEXT_USER_CS   0x2BULL
#define CONTEXT_USER_SS   0x33ULL


/*
 * ============================================================
 * Default RFLAGS
 * ============================================================
 */

#define CONTEXT_DEFAULT_RFLAGS 0x202ULL


/*
 * ============================================================
 * CPU Context
 * ============================================================
 */

/*
 * This is exactly the frame consumed by context_switch_from_irq in
 * kernel/context_switch.asm.  It starts at RSP after PUSHALL in the IRQ
 * stub and ends with the CPU IRETQ frame.  Ring 0 interrupts do not push an
 * old RSP/SS, so they deliberately are not fields of this structure.
 */
typedef struct __attribute__((packed))
{
    uint64_t rax;
    uint64_t rbx;
    uint64_t rcx;
    uint64_t rdx;

    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;

    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r11;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;

    uint64_t vector;      /* offset 120 */
    uint64_t error_code;  /* offset 128 */
    uint64_t rip;         /* offset 136 */
    uint64_t cs;          /* offset 144 */
    uint64_t rflags;      /* offset 152 */

} cpu_context_t;


/*
 * ============================================================
 * Context initialization
 * ============================================================
 */

void context_init(
    cpu_context_t *context,
    uint64_t rip,
    uint64_t stack_top
);


/*
 * Initialize a Ring 3 context.
 */

void context_init_user(
    cpu_context_t *context,
    uint64_t rip,
    uint64_t rsp
);


/*
 * Clear context.
 */

void context_clear(
    cpu_context_t *context
);


/*
 * Self-test.
 */

int context_self_test(void);

#endif
