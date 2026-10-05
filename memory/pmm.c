#include "pmm.h"
#include "biteos_config.h"

#if !BITEOS_SELFTEST
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#include "multiboot.h"
#include "serial.h"
#include "spinlock.h"

/*
 * Page-table frames are currently accessed through the bootstrap identity map.
 * That map covers the first 4 GiB, which is therefore the managed PMM ceiling
 * until VMM 2.0 provides a general physical direct map.
 */
#define PMM_MAX_PHYSICAL_MEMORY (4ULL * 1024ULL * 1024ULL * 1024ULL)
#define PMM_MAX_PAGES (PMM_MAX_PHYSICAL_MEMORY / PMM_PAGE_SIZE)

extern char kernel_start[];
extern char kernel_end[];

static uint8_t frame_state_table[PMM_MAX_PAGES];
static uint64_t total_pages;
static uint64_t free_pages;
static uint64_t used_pages;
static uint64_t reserved_pages;
static uint64_t total_memory_bytes;
static uint64_t available_memory_bytes;
static int pmm_ready;

/*
 * PMM global lock.
 *
 * Protects frame_state_table[] and the accounting counters against
 * concurrent alloc/free from multiple CPUs (e.g. reaper vs create).
 *
 * IRQ-safe (spin_lock_irqsave): the per-CPU reaper runs from the
 * context-switch path with whatever IF the incoming thread has, and
 * BiteOS shared allocators follow the same irqsave pattern as
 * serial/ipc/runqueue. Avoids same-CPU deadlock if an IRQ path ever
 * needs PMM while the interrupted context holds pmm_lock.
 *
 * Lock order (memory subsystem): heap_lock -> as_table_lock ->
 * vmm_lock -> pmm_lock (never reverse).
 */
static spinlock_t pmm_lock = SPINLOCK_INITIALIZER;


static uint64_t align_down(uint64_t value)
{
    return value & ~(PMM_PAGE_SIZE - 1ULL);
}

static uint64_t align_up(uint64_t value)
{
    if (value > PMM_MAX_PHYSICAL_MEMORY - (PMM_PAGE_SIZE - 1ULL))
        return PMM_MAX_PHYSICAL_MEMORY;
    return (value + PMM_PAGE_SIZE - 1ULL) & ~(PMM_PAGE_SIZE - 1ULL);
}

static void add_saturating(uint64_t *total, uint64_t value)
{
    if (UINT64_MAX - *total < value)
        *total = UINT64_MAX;
    else
        *total += value;
}

static int address_to_page(uint64_t address, uint64_t *page)
{
    if ((address & (PMM_PAGE_SIZE - 1ULL)) != 0 ||
        address >= PMM_MAX_PHYSICAL_MEMORY)
        return -1;

    *page = address / PMM_PAGE_SIZE;
    return 0;
}

static void make_frame_free(uint64_t page)
{
    if (frame_state_table[page] == PMM_FRAME_INVALID) {
        frame_state_table[page] = PMM_FRAME_FREE;
        total_pages++;
        free_pages++;
    }
}

static void mark_available_range(uint64_t address, uint64_t length)
{
    if (length == 0 || address >= PMM_MAX_PHYSICAL_MEMORY)
        return;

    uint64_t end = length > PMM_MAX_PHYSICAL_MEMORY - address
                       ? PMM_MAX_PHYSICAL_MEMORY
                       : address + length;
    uint64_t start = align_up(address);
    end = align_down(end);

    for (uint64_t page = start / PMM_PAGE_SIZE; start < end; start += PMM_PAGE_SIZE, page++)
        make_frame_free(page);
}

/* Reserve any managed frames that overlap [address, address + length). */
static void reserve_range(uint64_t address, uint64_t length)
{
    if (length == 0 || address >= PMM_MAX_PHYSICAL_MEMORY)
        return;

    uint64_t end = length > PMM_MAX_PHYSICAL_MEMORY - address
                       ? PMM_MAX_PHYSICAL_MEMORY
                       : address + length;
    uint64_t start = align_down(address);
    end = align_up(end);

    for (uint64_t page = start / PMM_PAGE_SIZE; start < end; start += PMM_PAGE_SIZE, page++) {
        if (frame_state_table[page] == PMM_FRAME_FREE) {
            frame_state_table[page] = PMM_FRAME_RESERVED;
            free_pages--;
            reserved_pages++;
        }
    }
}

static int validate_multiboot(uint64_t address, const multiboot_info_t **info_out,
                              const uint8_t **end_out)
{
    if (address == 0 || address > PMM_MAX_PHYSICAL_MEMORY - sizeof(multiboot_info_t))
        return -1;

    const multiboot_info_t *info = (const multiboot_info_t *)address;
    if (info->total_size < 16U || (uint64_t)info->total_size > PMM_MAX_PHYSICAL_MEMORY - address)
        return -1;

    const uint8_t *cursor = (const uint8_t *)info + sizeof(*info);
    const uint8_t *end = (const uint8_t *)info + info->total_size;
    int found_end = 0;

    while (cursor < end) {
        if ((uint64_t)(end - cursor) < sizeof(multiboot_tag_t))
            return -1;

        const multiboot_tag_t *tag = (const multiboot_tag_t *)cursor;
        if (tag->size < sizeof(*tag) || tag->size > (uint64_t)(end - cursor))
            return -1;

        uint64_t aligned_size = ((uint64_t)tag->size + 7ULL) & ~7ULL;
        if (aligned_size < tag->size || aligned_size > (uint64_t)(end - cursor))
            return -1;

        if (tag->type == MULTIBOOT_TAG_TYPE_MMAP) {
            if (tag->size < sizeof(multiboot_tag_mmap_t))
                return -1;
            const multiboot_tag_mmap_t *mmap = (const multiboot_tag_mmap_t *)tag;
            uint64_t entries_size = tag->size - sizeof(*mmap);
            if (mmap->entry_size < sizeof(multiboot_memory_map_entry_t) ||
                entries_size % mmap->entry_size != 0)
                return -1;
        } else if (tag->type == MULTIBOOT_TAG_TYPE_MODULE &&
                   tag->size < sizeof(multiboot_tag_module_t)) {
            return -1;
        } else if (tag->type == MULTIBOOT_TAG_TYPE_FRAMEBUFFER &&
                   tag->size < sizeof(multiboot_tag_framebuffer_t)) {
            return -1;
        }

        if (tag->type == MULTIBOOT_TAG_TYPE_END) {
            if (tag->size != sizeof(multiboot_tag_t) || cursor + aligned_size != end)
                return -1;
            found_end = 1;
            break;
        }

        cursor += aligned_size;
    }

    if (!found_end)
        return -1;

    *info_out = info;
    *end_out = end;
    return 0;
}

static void account_memory_map(const multiboot_tag_mmap_t *mmap)
{
    const uint8_t *entry_address = (const uint8_t *)mmap->entries;
    uint64_t entries_size = mmap->size - sizeof(*mmap);

    for (uint64_t offset = 0; offset < entries_size; offset += mmap->entry_size) {
        const multiboot_memory_map_entry_t *entry =
            (const multiboot_memory_map_entry_t *)(entry_address + offset);
        if (entry->type == MULTIBOOT_MEMORY_AVAILABLE) {
            /* Usable Multiboot RAM is the reliable measure of installed RAM. */
            add_saturating(&total_memory_bytes, entry->len);
            add_saturating(&available_memory_bytes, entry->len);
            mark_available_range(entry->addr, entry->len);
        }
    }
}

static void reserve_non_available_memory(const multiboot_tag_mmap_t *mmap)
{
    const uint8_t *entry_address = (const uint8_t *)mmap->entries;
    uint64_t entries_size = mmap->size - sizeof(*mmap);

    for (uint64_t offset = 0; offset < entries_size; offset += mmap->entry_size) {
        const multiboot_memory_map_entry_t *entry =
            (const multiboot_memory_map_entry_t *)(entry_address + offset);
        if (entry->type != MULTIBOOT_MEMORY_AVAILABLE)
            reserve_range(entry->addr, entry->len);
    }
}

static void reserve_multiboot_payloads(const multiboot_info_t *info, const uint8_t *end)
{
    const uint8_t *cursor = (const uint8_t *)info + sizeof(*info);

    while (cursor < end) {
        const multiboot_tag_t *tag = (const multiboot_tag_t *)cursor;
        uint64_t aligned_size = ((uint64_t)tag->size + 7ULL) & ~7ULL;

        if (tag->type == MULTIBOOT_TAG_TYPE_MODULE) {
            const multiboot_tag_module_t *module = (const multiboot_tag_module_t *)tag;
            if (module->mod_end > module->mod_start)
                reserve_range(module->mod_start, (uint64_t)module->mod_end - module->mod_start);
        } else if (tag->type == MULTIBOOT_TAG_TYPE_FRAMEBUFFER) {
            const multiboot_tag_framebuffer_t *framebuffer =
                (const multiboot_tag_framebuffer_t *)tag;
            uint64_t size = (uint64_t)framebuffer->pitch * framebuffer->height;
            if (framebuffer->height != 0 && size / framebuffer->height == framebuffer->pitch)
                reserve_range(framebuffer->address, size);
        }

        if (tag->type == MULTIBOOT_TAG_TYPE_END)
            break;
        cursor += aligned_size;
    }
}

static int pmm_free_page_internal(uint64_t address, int report)
{
    uint64_t page;
    if (address_to_page(address, &page) != 0) {
        if (report)
            serial_write_string("PMM: free rejected (invalid address)\n");
        return -1;
    }

    switch (frame_state_table[page]) {
    case PMM_FRAME_USED:
        frame_state_table[page] = PMM_FRAME_FREE;
        used_pages--;
        free_pages++;
        return 0;
    case PMM_FRAME_FREE:
        if (report)
            serial_write_string("PMM: free rejected (double free)\n");
        return -1;
    case PMM_FRAME_RESERVED:
        if (report)
            serial_write_string("PMM: free rejected (reserved frame)\n");
        return -1;
    default:
        if (report)
            serial_write_string("PMM: free rejected (non-usable frame)\n");
        return -1;
    }
}

static uint64_t pmm_alloc_page_from(uint64_t first_page)
{
    for (uint64_t page = first_page; page < PMM_MAX_PAGES; page++) {
        if (frame_state_table[page] == PMM_FRAME_FREE) {
            frame_state_table[page] = PMM_FRAME_USED;
            free_pages--;
            used_pages++;
            return page * PMM_PAGE_SIZE;
        }
    }

    return 0;
}

static int pmm_self_test(void)
{
    uint64_t first = pmm_alloc_page();
    uint64_t second = pmm_alloc_page();
    uint64_t third = pmm_alloc_page();
    if (first == 0 || second == 0 || third == 0 ||
        first == second || first == third || second == third)
        return -1;

    if (pmm_free_page_internal(second, 0) != 0 ||
        pmm_free_page_internal(second, 0) == 0)
        return -1;

    uint64_t reused = pmm_alloc_page();
    if (reused != second || pmm_free_page_internal(reused, 0) != 0 ||
        pmm_free_page_internal(first, 0) != 0 ||
        pmm_free_page_internal(third, 0) != 0)
        return -1;

    /* Exercise a frame above the former 1 GiB ceiling when Multiboot exposes it. */
    uint64_t high_frame = pmm_alloc_page_from((1024ULL * 1024ULL * 1024ULL) / PMM_PAGE_SIZE);
    if (high_frame != 0 && pmm_free_page_internal(high_frame, 0) != 0)
        return -1;

    /* This must never release the kernel image, stack, PMM data or boot tables. */
    return pmm_free_page_internal((uint64_t)kernel_start, 0) == -1 ? 0 : -1;
}

int pmm_init(uint64_t multiboot_magic, uint64_t multiboot_info)
{
    const multiboot_info_t *info;
    const uint8_t *info_end;

    pmm_ready = 0;
    if (multiboot_magic != MULTIBOOT2_BOOTLOADER_MAGIC ||
        validate_multiboot(multiboot_info, &info, &info_end) != 0)
        return -1;

    for (uint64_t page = 0; page < PMM_MAX_PAGES; page++)
        frame_state_table[page] = PMM_FRAME_INVALID;
    total_pages = 0;
    free_pages = 0;
    used_pages = 0;
    reserved_pages = 0;
    total_memory_bytes = 0;
    available_memory_bytes = 0;

    /* First pass: only Multiboot AVAILABLE regions can ever become allocatable. */
    const uint8_t *cursor = (const uint8_t *)info + sizeof(*info);
    while (cursor < info_end) {
        const multiboot_tag_t *tag = (const multiboot_tag_t *)cursor;
        if (tag->type == MULTIBOOT_TAG_TYPE_MMAP)
            account_memory_map((const multiboot_tag_mmap_t *)tag);
        if (tag->type == MULTIBOOT_TAG_TYPE_END)
            break;
        cursor += ((uint64_t)tag->size + 7ULL) & ~7ULL;
    }

    /* Second pass wins over overlapping AVAILABLE entries. */
    cursor = (const uint8_t *)info + sizeof(*info);
    while (cursor < info_end) {
        const multiboot_tag_t *tag = (const multiboot_tag_t *)cursor;
        if (tag->type == MULTIBOOT_TAG_TYPE_MMAP)
            reserve_non_available_memory((const multiboot_tag_mmap_t *)tag);
        if (tag->type == MULTIBOOT_TAG_TYPE_END)
            break;
        cursor += ((uint64_t)tag->size + 7ULL) & ~7ULL;
    }

    /* Kernel range includes bootstrap stack, active bootstrap page tables and PMM data. */
    reserve_range(0, (uint64_t)kernel_end);
    reserve_range(multiboot_info, info->total_size);
    reserve_multiboot_payloads(info, info_end);

    if (total_pages == 0)
        return -1;

    pmm_ready = 1;
#if BITEOS_SELFTEST
    if (pmm_self_test() != 0) {
        pmm_ready = 0;
        return -1;
    }
#endif
    return 0;
}

uint64_t pmm_alloc_page(void)
{
    if (!pmm_ready)
        return 0;

    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t page = pmm_alloc_page_from(1);
    spin_unlock_irqrestore(&pmm_lock, flags);
    return page;
}

int pmm_free_page(uint64_t address)
{
    if (!pmm_ready)
        return -1;

    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    int result = pmm_free_page_internal(address, 1);
    spin_unlock_irqrestore(&pmm_lock, flags);
    return result;
}

int pmm_reserve_page(uint64_t address)
{
    uint64_t page;
    if (!pmm_ready || address_to_page(address, &page) != 0)
        return -1;

    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    int result = -1;
    if (frame_state_table[page] == PMM_FRAME_FREE) {
        frame_state_table[page] = PMM_FRAME_RESERVED;
        free_pages--;
        reserved_pages++;
        result = 0;
    } else if (frame_state_table[page] == PMM_FRAME_RESERVED) {
        result = 0;
    }
    spin_unlock_irqrestore(&pmm_lock, flags);
    return result;
}

int pmm_is_free(uint64_t address)
{
    uint64_t page;
    if (!pmm_ready || address_to_page(address, &page) != 0)
        return 0;

    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    int result = frame_state_table[page] == PMM_FRAME_FREE;
    spin_unlock_irqrestore(&pmm_lock, flags);
    return result;
}

pmm_frame_state_t pmm_frame_state(uint64_t address)
{
    uint64_t page;
    if (!pmm_ready || address_to_page(address, &page) != 0)
        return PMM_FRAME_INVALID;

    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    pmm_frame_state_t state = (pmm_frame_state_t)frame_state_table[page];
    spin_unlock_irqrestore(&pmm_lock, flags);
    return state;
}

uint64_t pmm_free_page_count(void)
{
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t value = free_pages;
    spin_unlock_irqrestore(&pmm_lock, flags);
    return value;
}

uint64_t pmm_total_page_count(void)
{
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t value = total_pages;
    spin_unlock_irqrestore(&pmm_lock, flags);
    return value;
}

uint64_t pmm_used_page_count(void)
{
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t value = used_pages;
    spin_unlock_irqrestore(&pmm_lock, flags);
    return value;
}

uint64_t pmm_reserved_page_count(void)
{
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t value = reserved_pages;
    spin_unlock_irqrestore(&pmm_lock, flags);
    return value;
}

uint64_t pmm_total_memory_bytes(void)
{
    return total_memory_bytes;
}

uint64_t pmm_available_memory_bytes(void)
{
    return available_memory_bytes;
}


void pmm_dump_stats(void)
{
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t total_bytes = total_memory_bytes;
    uint64_t avail_bytes = available_memory_bytes;
    uint64_t total = total_pages;
    uint64_t free = free_pages;
    uint64_t used = used_pages;
    uint64_t reserved = reserved_pages;
    spin_unlock_irqrestore(&pmm_lock, flags);

    serial_write_string("PMM initialized\nTotal memory: ");
    serial_write_u64(total_bytes / 1024ULL);
    serial_write_string(" KiB\nAvailable memory: ");
    serial_write_u64(avail_bytes / 1024ULL);
    serial_write_string(" KiB\nManaged frames: ");
    serial_write_u64(total);
    serial_write_string("\nFree frames: ");
    serial_write_u64(free);
    serial_write_string("\nUsed frames: ");
    serial_write_u64(used);
    serial_write_string("\nReserved frames: ");
    serial_write_u64(reserved);
    serial_write_string("\n");
}
