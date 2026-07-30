#ifndef ISR_H
#define ISR_H

#include <stdint.h>

typedef struct __attribute__((packed)) {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags;
} registers_t;

void isr_handler(registers_t* regs);
void irq_handler(registers_t* regs);

#endif