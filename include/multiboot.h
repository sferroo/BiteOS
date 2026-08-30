#ifndef MULTIBOOT_H
#define MULTIBOOT_H

#include <stdint.h>

/* Magic Number Multiboot2 */
#define MULTIBOOT2_BOOTLOADER_MAGIC 0x36D76289

/* Header comune di ogni tag */
typedef struct
{
    uint32_t type;
    uint32_t size;
} multiboot_tag_t;

/* Header principale */
typedef struct
{
    uint32_t total_size;
    uint32_t reserved;
} multiboot_info_t;

/* Entry della Memory Map */
typedef struct
{
    uint64_t addr;
    uint64_t len;
    uint32_t type;
    uint32_t zero;
} multiboot_memory_map_entry_t;

/* Tag Memory Map */
typedef struct
{
    uint32_t type;
    uint32_t size;

    uint32_t entry_size;
    uint32_t entry_version;

    multiboot_memory_map_entry_t entries[];
} multiboot_tag_mmap_t;

/* Tag module: the module payload is outside the Multiboot information block. */
typedef struct
{
    uint32_t type;
    uint32_t size;
    uint32_t mod_start;
    uint32_t mod_end;
    char string[];
} multiboot_tag_module_t;

/* Common portion of the framebuffer tag. */
typedef struct
{
    uint32_t type;
    uint32_t size;
    uint64_t address;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t bpp;
    uint8_t framebuffer_type;
    uint16_t reserved;
} multiboot_tag_framebuffer_t;

/* Tipi di memoria */
#define MULTIBOOT_MEMORY_AVAILABLE 1
#define MULTIBOOT_MEMORY_RESERVED  2

/* Tipi di tag */
#define MULTIBOOT_TAG_TYPE_END          0
#define MULTIBOOT_TAG_TYPE_MODULE       3
#define MULTIBOOT_TAG_TYPE_MMAP         6
#define MULTIBOOT_TAG_TYPE_FRAMEBUFFER  8
#define MULTIBOOT_TAG_TYPE_ACPI_NEW     15

#endif
