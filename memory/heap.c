#include "heap.h"
#include "pmm.h"
#include "vmm.h"
#include "spinlock.h"

/*
 * The bootstrap identity map occupies the first 4 GiB.  The heap must live
 * outside that range: otherwise its first 4 KiB mapping would collide with
 * an existing 2 MiB bootstrap mapping.
 */
#define HEAP_START    0x0000000100000000ULL
#define HEAP_MAX_SIZE (16ULL * 1024ULL * 1024ULL)
#define HEAP_ALIGNMENT 16ULL

static uint64_t heap_current;
static uint64_t heap_mapped_end;
static int heap_ready;

typedef struct heap_block {
    uint64_t size;
    struct heap_block *next;
    uint64_t is_free;
    uint64_t reserved;
} heap_block_t;

static heap_block_t *first_block;

/*
 * Heap global lock.
 *
 * Protects the bump pointer, freelist and mapped-end watermark.
 * IRQ-safe for the same reasons as pmm_lock (reaper / SMP callers).
 *
 * Ordering: acquire heap_lock BEFORE vmm_lock / pmm_lock. kmalloc may
 * call vmm_map_page and pmm_alloc_page while holding heap_lock.
 */
static spinlock_t heap_lock = SPINLOCK_INITIALIZER;


static int map_until(uint64_t address)
{
    while (heap_mapped_end < address) {
        uint64_t physical_page = pmm_alloc_page();
        if (physical_page == 0 ||
            vmm_map_page(heap_mapped_end, physical_page, VMM_PAGE_WRITABLE) != 0) {
            if (physical_page != 0)
                pmm_free_page(physical_page);
            return -1;
        }
        heap_mapped_end += PMM_PAGE_SIZE;
    }

    return 0;
}

int heap_init(void)
{
    heap_current = HEAP_START;
    heap_mapped_end = HEAP_START;
    first_block = 0;
    heap_ready = 1;

    uint64_t *test = (uint64_t *)kmalloc(sizeof(*test));
    if (test == 0) {
        heap_ready = 0;
        return -1;
    }

    *test = 0x4845415054455354ULL;
    if (*test != 0x4845415054455354ULL) {
        heap_ready = 0;
        return -1;
    }

    kfree(test);
    return 0;
}

void *kmalloc(uint64_t size)
{
    if (!heap_ready || size == 0)
        return 0;

    uint64_t aligned_size = (size + HEAP_ALIGNMENT - 1) & ~(HEAP_ALIGNMENT - 1);
    if (aligned_size < size)
        return 0;

    uint64_t flags = spin_lock_irqsave(&heap_lock);

    for (heap_block_t *block = first_block; block != 0; block = block->next) {
        if (block->is_free && block->size >= aligned_size) {
            block->is_free = 0;
            spin_unlock_irqrestore(&heap_lock, flags);
            return block + 1;
        }
    }

    uint64_t allocation_end = heap_current + sizeof(heap_block_t) + aligned_size;
    if (allocation_end < heap_current || allocation_end > HEAP_START + HEAP_MAX_SIZE ||
        map_until(allocation_end) != 0) {
        spin_unlock_irqrestore(&heap_lock, flags);
        return 0;
    }

    heap_block_t *block = (heap_block_t *)heap_current;
    block->size = aligned_size;
    block->next = 0;
    block->is_free = 0;
    block->reserved = 0;

    if (first_block == 0) {
        first_block = block;
    } else {
        heap_block_t *last_block = first_block;
        while (last_block->next != 0)
            last_block = last_block->next;
        last_block->next = block;
    }

    heap_current = allocation_end;
    void *result = block + 1;
    spin_unlock_irqrestore(&heap_lock, flags);
    return result;
}

void kfree(void *pointer)
{
    if (pointer == 0)
        return;

    uint64_t flags = spin_lock_irqsave(&heap_lock);
    for (heap_block_t *block = first_block; block != 0; block = block->next) {
        if (block + 1 == pointer) {
            block->is_free = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&heap_lock, flags);
}
