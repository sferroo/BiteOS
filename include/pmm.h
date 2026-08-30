#ifndef PMM_H
#define PMM_H

#include <stdint.h>

#define PMM_PAGE_SIZE 4096ULL

typedef enum {
    PMM_FRAME_INVALID = 0,
    PMM_FRAME_FREE,
    PMM_FRAME_USED,
    PMM_FRAME_RESERVED,
} pmm_frame_state_t;

int pmm_init(uint64_t multiboot_magic, uint64_t multiboot_info);
uint64_t pmm_alloc_page(void);
int pmm_free_page(uint64_t address);
int pmm_reserve_page(uint64_t address);
int pmm_is_free(uint64_t address);
pmm_frame_state_t pmm_frame_state(uint64_t address);
uint64_t pmm_free_page_count(void);
uint64_t pmm_total_page_count(void);
uint64_t pmm_used_page_count(void);
uint64_t pmm_reserved_page_count(void);
uint64_t pmm_total_memory_bytes(void);
uint64_t pmm_available_memory_bytes(void);
void pmm_dump_stats(void);

#endif
