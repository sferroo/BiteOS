#include "gdt.h"
#include <stdint.h>

struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_middle;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

extern void gdt_flush(uint64_t gdt_ptr_addr);

#define GDT_ENTRIES 3

static struct gdt_entry gdt[GDT_ENTRIES];
static struct gdt_ptr   gdtp;

static void gdt_set_entry(int index, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran)
{
    gdt[index].base_low    = (uint16_t)(base & 0xFFFF);
    gdt[index].base_middle = (uint8_t)((base >> 16) & 0xFF);
    gdt[index].base_high   = (uint8_t)((base >> 24) & 0xFF);

    gdt[index].limit_low    = (uint16_t)(limit & 0xFFFF);
    gdt[index].granularity  = (uint8_t)((limit >> 16) & 0x0F);
    gdt[index].granularity |= gran & 0xF0;

    gdt[index].access = access;
}

void gdt_init(void)
{
    gdtp.limit = (sizeof(struct gdt_entry) * GDT_ENTRIES) - 1;
    gdtp.base  = (uint64_t)&gdt;

    gdt_set_entry(0, 0, 0, 0, 0);           // descrittore nullo, obbligatorio
    gdt_set_entry(1, 0, 0, 0x9A, 0x20);     // kernel code: present|S|exec|read, L=1 (64 bit)
    gdt_set_entry(2, 0, 0, 0x92, 0x00);     // kernel data: present|S|writable

    gdt_flush((uint64_t)&gdtp);
}