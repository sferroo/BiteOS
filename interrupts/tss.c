#include "tss.h"

#define TSS_STACK_SIZE (16U * 1024U)

/*
 * Bootstrap-only stacks.  A scheduler will replace rsp0 with each thread's
 * kernel stack; IST stacks remain per-CPU emergency stacks.
 */
static uint8_t rsp0_stack[TSS_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t double_fault_stack[TSS_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t nmi_stack[TSS_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t machine_check_stack[TSS_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t page_fault_stack[TSS_STACK_SIZE] __attribute__((aligned(16)));
static tss_t tss __attribute__((aligned(16)));

static uint64_t stack_top(uint8_t *stack)
{
    return (uint64_t)(stack + TSS_STACK_SIZE);
}

void tss_init_bootstrap(void)
{
    tss = (tss_t){0};
    tss.rsp0 = stack_top(rsp0_stack);
    tss.ist1 = stack_top(double_fault_stack);
    tss.ist2 = stack_top(nmi_stack);
    tss.ist3 = stack_top(machine_check_stack);
    tss.ist4 = stack_top(page_fault_stack);

    /* An offset beyond the TSS limit denies I/O instructions from CPL3. */
    tss.io_map_base = (uint16_t)sizeof(tss);
}

const tss_t *tss_get(void)
{
    return &tss;
}

void tss_set_rsp0(uint64_t stack_top_address)
{
    tss.rsp0 = stack_top_address;
}
