#ifndef GDT_H
#define GDT_H

#include <stdint.h>

#define GDT_MAX_CPUS 64ULL

#define KERNEL_CODE_SELECTOR 0x08
#define KERNEL_DATA_SELECTOR 0x10

#define TSS_SELECTOR         0x18

#define USER_CODE_SELECTOR   0x28
#define USER_DATA_SELECTOR   0x30


/*
 * Initialize BSP GDT.
 */
void gdt_init(void);


/*
 * Initialize and load GDT for a logical CPU.
 *
 * Must run on the target CPU.
 */
int gdt_init_cpu(
    uint64_t cpu_id
);


/*
 * Return GDT base for a CPU.
 */
uint64_t gdt_get_base(
    uint64_t cpu_id
);


/*
 * Return TSS selector.
 */
uint16_t gdt_tss_selector(void);

#endif