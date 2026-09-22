#ifndef MULTIBOOT_H
#define MULTIBOOT_H

#include <stdint.h>


/*
 * ============================================================
 * Multiboot2
 * ============================================================
 */

#define MULTIBOOT2_BOOTLOADER_MAGIC 0x36d76289U


/*
 * ============================================================
 * Generic Multiboot2 tag
 * ============================================================
 */

typedef struct
{
    uint32_t type;
    uint32_t size;
} multiboot_tag_t;


/*
 * ============================================================
 * Multiboot2 information header
 * ============================================================
 */

typedef struct
{
    uint32_t total_size;
    uint32_t reserved;
} multiboot_info_t;


/*
 * ============================================================
 * Memory Map
 * ============================================================
 */

typedef struct
{
    uint64_t addr;
    uint64_t len;
    uint32_t type;
    uint32_t zero;
} multiboot_memory_map_entry_t;


typedef struct
{
    uint32_t type;
    uint32_t size;

    uint32_t entry_size;
    uint32_t entry_version;

    multiboot_memory_map_entry_t entries[];

} multiboot_tag_mmap_t;


/*
 * ============================================================
 * Module
 * ============================================================
 */

typedef struct
{
    uint32_t type;
    uint32_t size;

    uint32_t mod_start;
    uint32_t mod_end;

    char string[];

} multiboot_tag_module_t;


/*
 * ============================================================
 * Framebuffer
 * ============================================================
 */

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


/*
 * ============================================================
 * ACPI
 * ============================================================
 *
 * Multiboot2:
 *
 *     14 = ACPI old
 *     15 = ACPI new
 *
 * Both contain an RSDP structure immediately after
 * the generic 8-byte Multiboot tag header.
 */

#define MULTIBOOT_TAG_TYPE_ACPI_OLD 14
#define MULTIBOOT_TAG_TYPE_ACPI_NEW 15


/*
 * ============================================================
 * Memory types
 * ============================================================
 */

#define MULTIBOOT_MEMORY_AVAILABLE 1
#define MULTIBOOT_MEMORY_RESERVED  2


/*
 * ============================================================
 * Multiboot2 tag types
 * ============================================================
 */

#define MULTIBOOT_TAG_TYPE_END          0
#define MULTIBOOT_TAG_TYPE_MODULE       3
#define MULTIBOOT_TAG_TYPE_MMAP         6
#define MULTIBOOT_TAG_TYPE_FRAMEBUFFER  8


#endif