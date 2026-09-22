#include "gdt.h"
#include "tss.h"

#include <stdint.h>


/*
 * ============================================================
 * GDT structures
 * ============================================================
 */

struct gdt_entry
{
    uint16_t limit_low;
    uint16_t base_low;

    uint8_t base_middle;

    uint8_t access;

    uint8_t granularity;

    uint8_t base_high;

} __attribute__((packed));


struct gdt_ptr
{
    uint16_t limit;
    uint64_t base;

} __attribute__((packed));


/*
 * ============================================================
 * GDT layout
 * ============================================================
 *
 * 0x00  NULL
 * 0x08  Kernel Code
 * 0x10  Kernel Data
 * 0x18  TSS low
 * 0x20  TSS high
 * 0x28  User Code
 * 0x30  User Data
 *
 * ============================================================
 */

#define GDT_ENTRIES 7

#define GDT_KERNEL_CODE 1
#define GDT_KERNEL_DATA 2
#define GDT_TSS_LOW     3
#define GDT_USER_CODE   5
#define GDT_USER_DATA   6


/*
 * ============================================================
 * Per-CPU GDT state
 * ============================================================
 */

static struct gdt_entry gdt_table[GDT_MAX_CPUS][GDT_ENTRIES]
    __attribute__((aligned(16)));

static struct gdt_ptr gdt_ptr_table[GDT_MAX_CPUS]
    __attribute__((aligned(16)));


/*
 * ============================================================
 * Assembly loader
 * ============================================================
 */

extern void gdt_flush(
    uint64_t gdt_ptr_addr
);


/*
 * ============================================================
 * Normal descriptor
 * ============================================================
 */

static void gdt_set_entry(
    struct gdt_entry *gdt,
    int index,
    uint32_t base,
    uint32_t limit,
    uint8_t access,
    uint8_t gran
)
{
    gdt[index].base_low =
        (uint16_t)(base & 0xFFFFU);

    gdt[index].base_middle =
        (uint8_t)((base >> 16) & 0xFFU);

    gdt[index].base_high =
        (uint8_t)((base >> 24) & 0xFFU);


    gdt[index].limit_low =
        (uint16_t)(limit & 0xFFFFU);

    gdt[index].granularity =
        (uint8_t)((limit >> 16) & 0x0FU);

    gdt[index].granularity |=
        gran & 0xF0U;

    gdt[index].access =
        access;
}


/*
 * ============================================================
 * 64-bit TSS descriptor
 * ============================================================
 */

static void gdt_set_tss(
    struct gdt_entry *gdt,
    int index,
    uint64_t base,
    uint32_t limit
)
{
    uint64_t descriptor = 0;


    descriptor |=
        (uint64_t)(limit & 0xFFFFU);


    descriptor |=
        (base & 0xFFFFFFULL)
        << 16;


    /*
     * Present
     * DPL 0
     * System
     * Available 64-bit TSS
     */

    descriptor |=
        0x89ULL << 40;


    descriptor |=
        (uint64_t)((limit >> 16) & 0x0FU)
        << 48;


    descriptor |=
        ((base >> 24) & 0xFFULL)
        << 56;


    /*
     * TSS occupies entries 3 and 4.
     */

    ((uint64_t *)gdt)[index] =
        descriptor;

    ((uint64_t *)gdt)[index + 1] =
        base >> 32;
}


/*
 * ============================================================
 * CPU GDT initialization
 * ============================================================
 */

int gdt_init_cpu(
    uint64_t cpu_id
)
{
    if (cpu_id >= GDT_MAX_CPUS)
    {
        return -1;
    }


    struct gdt_entry *gdt =
        gdt_table[cpu_id];


    /*
     * Clear entire GDT.
     */

    for (uint64_t i = 0;
         i < GDT_ENTRIES;
         i++)
    {
        gdt_set_entry(
            gdt,
            (int)i,
            0,
            0,
            0,
            0
        );
    }


    /*
     * Kernel Code.
     */

    gdt_set_entry(
        gdt,
        GDT_KERNEL_CODE,
        0,
        0,
        0x9A,
        0x20
    );


    /*
     * Kernel Data.
     */

    gdt_set_entry(
        gdt,
        GDT_KERNEL_DATA,
        0,
        0,
        0x92,
        0x00
    );


    /*
     * Per-CPU TSS.
     */

    const tss_t *tss =
        tss_get_cpu(cpu_id);


    if (tss == 0)
    {
        return -1;
    }


    gdt_set_tss(
        gdt,
        GDT_TSS_LOW,
        (uint64_t)tss,
        sizeof(tss_t) - 1U
    );


    /*
     * User Code.
     */

    gdt_set_entry(
        gdt,
        GDT_USER_CODE,
        0,
        0,
        0xFA,
        0x20
    );


    /*
     * User Data.
     */

    gdt_set_entry(
        gdt,
        GDT_USER_DATA,
        0,
        0,
        0xF2,
        0x00
    );


    /*
     * Descriptor pointer.
     */

    gdt_ptr_table[cpu_id].limit =
        (uint16_t)(
            sizeof(gdt_table[cpu_id]) - 1U
        );

    gdt_ptr_table[cpu_id].base =
        (uint64_t)gdt;


    /*
     * Load GDT on THIS CPU.
     */

    gdt_flush(
        (uint64_t)&gdt_ptr_table[cpu_id]
    );


    /*
     * Load THIS CPU's TSS.
     */

    uint16_t selector =
        TSS_SELECTOR;


    __asm__ __volatile__(
        "ltr %0"
        :
        : "rm"(selector)
        : "memory"
    );


    return 0;
}


/*
 * ============================================================
 * BSP wrapper
 * ============================================================
 */

void gdt_init(void)
{
    (void)gdt_init_cpu(0);
}


/*
 * ============================================================
 * GDT base
 * ============================================================
 */

uint64_t gdt_get_base(
    uint64_t cpu_id
)
{
    if (cpu_id >= GDT_MAX_CPUS)
    {
        return 0;
    }

    return gdt_ptr_table[cpu_id].base;
}


/*
 * ============================================================
 * TSS selector
 * ============================================================
 */

uint16_t gdt_tss_selector(void)
{
    return TSS_SELECTOR;
}