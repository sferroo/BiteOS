#include "gdt.h"
#include "tss.h"

#include <stdint.h>


/*
 * ============================================================
 * GDT entry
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


/*
 * ============================================================
 * GDT pointer
 * ============================================================
 */

struct gdt_ptr
{
    uint16_t limit;
    uint64_t base;

} __attribute__((packed));


extern void gdt_flush(
    uint64_t gdt_ptr_addr
);


/*
 * ============================================================
 * GDT layout
 * ============================================================
 *
 * 0x00  Null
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

#define KERNEL_CODE_SELECTOR 0x08
#define KERNEL_DATA_SELECTOR 0x10

#define TSS_SELECTOR         0x18

#define USER_CODE_SELECTOR   0x28
#define USER_DATA_SELECTOR   0x30


static struct gdt_entry gdt[GDT_ENTRIES];

static struct gdt_ptr gdtp;


/*
 * ============================================================
 * Set normal descriptor
 * ============================================================
 */

static void gdt_set_entry(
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
 * Set 64-bit TSS descriptor
 * ============================================================
 */

static void gdt_set_tss(
    int index,
    uint64_t base,
    uint32_t limit
)
{
    uint64_t descriptor = 0;


    descriptor |=
        (uint64_t)(limit & 0xFFFFU);

    descriptor |=
        (base & 0xFFFFFFULL) << 16;

    /*
     * 0x89:
     *
     * P = 1
     * DPL = 0
     * S = 0
     * Type = available 64-bit TSS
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
     * TSS occupies TWO GDT entries.
     */

    ((uint64_t *)gdt)[index] =
        descriptor;

    ((uint64_t *)gdt)[index + 1] =
        base >> 32;
}


/*
 * ============================================================
 * GDT initialization
 * ============================================================
 */

void gdt_init(void)
{
    gdtp.limit =
        (sizeof(gdt) - 1);

    gdtp.base =
        (uint64_t)&gdt;


    /*
     * --------------------------------------------------------
     * Null descriptor
     * --------------------------------------------------------
     */

    gdt_set_entry(
        0,
        0,
        0,
        0,
        0
    );


    /*
     * --------------------------------------------------------
     * Kernel Code
     * --------------------------------------------------------
     *
     * 0x9A:
     *
     * Present
     * Ring 0
     * Code
     * Readable
     *
     * 0x20:
     *
     * Long mode
     */

    gdt_set_entry(
        1,
        0,
        0,
        0x9A,
        0x20
    );


    /*
     * --------------------------------------------------------
     * Kernel Data
     * --------------------------------------------------------
     */

    gdt_set_entry(
        2,
        0,
        0,
        0x92,
        0x00
    );


    /*
     * --------------------------------------------------------
     * TSS
     * --------------------------------------------------------
     */

    gdt_set_tss(
        3,
        (uint64_t)tss_get(),
        sizeof(tss_t) - 1U
    );


    /*
     * --------------------------------------------------------
     * User Code
     * --------------------------------------------------------
     *
     * 0xFA:
     *
     * Present
     * DPL = 3
     * Code
     * Readable
     *
     * 0x20:
     *
     * Long mode
     */

    gdt_set_entry(
        5,
        0,
        0,
        0xFA,
        0x20
    );


    /*
     * --------------------------------------------------------
     * User Data
     * --------------------------------------------------------
     *
     * 0xF2:
     *
     * Present
     * DPL = 3
     * Data
     * Writable
     */

    gdt_set_entry(
        6,
        0,
        0,
        0xF2,
        0x00
    );


    /*
     * --------------------------------------------------------
     * Load GDT
     * --------------------------------------------------------
     */

    gdt_flush(
        (uint64_t)&gdtp
    );


    /*
     * --------------------------------------------------------
     * Load TSS
     * --------------------------------------------------------
     */

    uint16_t selector =
        TSS_SELECTOR;

    __asm__ __volatile__(
        "ltr %0"
        :
        : "rm"(selector)
        : "memory"
    );
}