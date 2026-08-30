#ifndef TSS_H
#define TSS_H

#include <stdint.h>

/* 64-bit Task State Segment.  The I/O bitmap is intentionally absent. */
typedef struct __attribute__((packed)) {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t io_map_base;
} tss_t;

enum {
    TSS_IST_DOUBLE_FAULT = 1,
    TSS_IST_NMI = 2,
    TSS_IST_MACHINE_CHECK = 3,
    TSS_IST_PAGE_FAULT = 4,
};

void tss_init_bootstrap(void);
const tss_t *tss_get(void);
void tss_set_rsp0(uint64_t stack_top);

#endif
