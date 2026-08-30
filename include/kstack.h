#ifndef KSTACK_H
#define KSTACK_H

#include <stdint.h>

#define KSTACK_PAGE_COUNT 4ULL
#define KSTACK_PAGE_SIZE  0x1000ULL
#define KSTACK_SIZE       (KSTACK_PAGE_COUNT * KSTACK_PAGE_SIZE)

/*
 * Dedicated virtual area for kernel stacks.
 *
 * Layout for each stack:
 *
 *   +-----------------------+ HIGH
 *   |      STACK PAGE       |
 *   +-----------------------+
 *   |      STACK PAGE       |
 *   +-----------------------+
 *   |      STACK PAGE       |
 *   +-----------------------+
 *   |      STACK PAGE       |
 *   +-----------------------+
 *   |      GUARD PAGE       |
 *   +-----------------------+ LOW
 *
 * Guard page is intentionally left unmapped.
 */
#define KSTACK_BASE 0xFFFF900000000000ULL

typedef struct
{
    uint64_t virtual_base;
    uint64_t virtual_top;

    uint64_t guard_page;

    uint64_t physical_pages[KSTACK_PAGE_COUNT];

    uint64_t page_count;

    int active;

} kernel_stack_t;


/*
 * Initialize Kernel Stack Manager.
 */
int kstack_init(void);


/*
 * Allocate a kernel stack.
 */
int kstack_create(kernel_stack_t *stack);


/*
 * Destroy a kernel stack.
 */
int kstack_destroy(kernel_stack_t *stack);


/*
 * Return the initial stack pointer.
 */
uint64_t kstack_top(const kernel_stack_t *stack);


/*
 * Kernel Stack Manager self-test.
 */
int kstack_self_test(void);

#endif