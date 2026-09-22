#include "address_space.h"
#include "vmm.h"
#include "pmm.h"
#include "serial.h"

/*
 * ============================================================
 * Constants
 * ============================================================
 */

#define ADDRESS_SPACE_ENTRIES 512ULL

#define ADDRESS_SPACE_PAGE_MASK \
    0x000FFFFFFFFFF000ULL

#define ADDRESS_SPACE_MAX 32ULL

/*
 * Minimal kernel low-half mapping.
 *
 * VGA text buffer:
 *
 *     virtual  0x000B8000
 *     physical 0x000B8000
 *
 * USER is intentionally not enabled.
 */

#define ADDRESS_SPACE_VGA_ADDRESS \
    0x00000000000B8000ULL

#define ADDRESS_SPACE_VGA_PHYSICAL \
    0x00000000000B8000ULL

#define ADDRESS_SPACE_KERNEL_LOW_FLAGS \
    (VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE)


/*
 * ============================================================
 * Address-space storage
 * ============================================================
 */

static address_space_t kernel_space;

static address_space_t *current_space;

static address_space_t spaces[
    ADDRESS_SPACE_MAX
];

static uint8_t space_used[
    ADDRESS_SPACE_MAX
];


/*
 * ============================================================
 * Helpers
 * ============================================================
 */

static uint64_t *table_from_physical(
    uint64_t physical_address)
{
    if (physical_address == 0)
        return 0;

    return (uint64_t *)
        vmm_phys_to_virt(
            physical_address);
}


static void clear_table(
    uint64_t *table)
{
    if (table == 0)
        return;

    for (uint64_t i = 0;
         i < ADDRESS_SPACE_ENTRIES;
         i++)
    {
        table[i] = 0;
    }
}


static uint64_t get_current_cr3(void)
{
    uint64_t cr3;

    __asm__ __volatile__(
        "mov %%cr3, %0"
        : "=r"(cr3)
    );

    return
        cr3 &
        ADDRESS_SPACE_PAGE_MASK;
}


/*
 * ============================================================
 * Kernel mappings
 * ============================================================
 *
 * Higher-half kernel mappings are shared.
 *
 * Lower-half mappings remain private except for the minimal
 * kernel mapping explicitly installed below.
 *
 * ============================================================
 */

static int copy_kernel_mappings(
    uint64_t *destination)
{
    if (destination == 0)
        return -1;

    uint64_t current_pml4_physical =
        get_current_cr3();

    uint64_t *current_pml4 =
        table_from_physical(
            current_pml4_physical);

    if (current_pml4 == 0)
        return -1;

    /*
     * Higher half:
     *
     * PML4 entries 256-511.
     */

    for (uint64_t index = 256;
         index < ADDRESS_SPACE_ENTRIES;
         index++)
    {
        destination[index] =
            current_pml4[index];
    }

    return 0;
}


/*
 * ============================================================
 * Minimal kernel low-half mappings
 * ============================================================
 *
 * Every process address space receives the VGA text buffer.
 *
 * This is required so Ring 0 kernel code can continue to use
 * VGA while a process address space is active.
 *
 * USER is deliberately NOT present.
 *
 * Therefore user-mode code cannot access 0xB8000.
 *
 * ============================================================
 */

static int map_kernel_low_mappings(
    address_space_t *space)
{
    if (space == 0)
        return -1;

    if (space->pml4_physical == 0)
        return -1;

    if (vmm_map_page_in_space(
            space->pml4_physical,
            ADDRESS_SPACE_VGA_ADDRESS,
            ADDRESS_SPACE_VGA_PHYSICAL,
            ADDRESS_SPACE_KERNEL_LOW_FLAGS) != 0)
    {
        serial_write_string(
            "AS: VGA kernel mapping FAILED\n");

        return -1;
    }

    serial_write_string(
        "AS: kernel low mappings ready\n");

    return 0;
}


/*
 * ============================================================
 * Create
 * ============================================================
 */

address_space_t *address_space_create(void)
{
    uint64_t slot;

    /*
     * Find free descriptor.
     */

    for (slot = 0;
         slot < ADDRESS_SPACE_MAX;
         slot++)
    {
        if (!space_used[slot])
            break;
    }

    if (slot >= ADDRESS_SPACE_MAX)
    {
        serial_write_string(
            "AS: address-space limit reached\n");

        return 0;
    }


    /*
     * Allocate PML4.
     */

    uint64_t pml4_physical =
        pmm_alloc_page();

    if (pml4_physical == 0)
    {
        serial_write_string(
            "AS: PML4 allocation FAILED\n");

        return 0;
    }


    uint64_t *new_pml4 =
        table_from_physical(
            pml4_physical);

    if (new_pml4 == 0)
    {
        pmm_free_page(
            pml4_physical);

        return 0;
    }


    /*
     * Start with a completely empty PML4.
     */

    clear_table(
        new_pml4);


    /*
     * Copy kernel / Direct Map mappings.
     */

    if (copy_kernel_mappings(
            new_pml4) != 0)
    {
        pmm_free_page(
            pml4_physical);

        serial_write_string(
            "AS: kernel mapping copy FAILED\n");

        return 0;
    }


    /*
     * Register descriptor before installing the explicit
     * low-half kernel mapping.
     */

    spaces[slot].pml4_physical =
        pml4_physical;


    /*
     * Install minimal kernel low-half mappings.
     */

    if (map_kernel_low_mappings(
            &spaces[slot]) != 0)
    {
        spaces[slot].pml4_physical = 0;

        pmm_free_page(
            pml4_physical);

        serial_write_string(
            "AS: kernel low mapping FAILED\n");

        return 0;
    }


    space_used[slot] = 1;


    serial_write_string(
        "AS: address space created\n");


    return &spaces[slot];
}


/*
 * ============================================================
 * Destroy
 * ============================================================
 */

int address_space_destroy(
    address_space_t *space)
{
    if (space == 0)
        return -1;


    if (space == &kernel_space)
        return -1;


    if (space == current_space)
        return -1;


    if (space->pml4_physical == 0)
        return -1;


    /*
     * Remove the automatically installed VGA mapping.
     *
     * The physical VGA page itself is NOT freed.
     */

    if (vmm_unmap_page_in_space(
            space->pml4_physical,
            ADDRESS_SPACE_VGA_ADDRESS) != 0)
    {
        serial_write_string(
            "AS: VGA mapping cleanup FAILED\n");

        return -1;
    }


    /*
     * User mappings and dynamically-created tables must have
     * already been unmapped.
     *
     * The PML4 itself can then be returned to PMM.
     */

    if (pmm_free_page(
            space->pml4_physical) != 0)
    {
        serial_write_string(
            "AS: PML4 free FAILED\n");

        return -1;
    }


    /*
     * Release descriptor.
     */

    for (uint64_t i = 0;
         i < ADDRESS_SPACE_MAX;
         i++)
    {
        if (&spaces[i] == space)
        {
            space_used[i] = 0;
            break;
        }
    }


    space->pml4_physical = 0;


    return 0;
}


/*
 * ============================================================
 * Switch
 * ============================================================
 *
 * WARNING:
 *
 * This function performs a real CR3 switch.
 *
 * It should only be used when the target address space contains
 * all mappings required by the currently executing kernel.
 *
 * ============================================================
 */

int address_space_switch(
    address_space_t *space)
{
    if (space == 0)
        return -1;


    if (space->pml4_physical == 0)
        return -1;


    /*
     * Avoid unnecessary CR3 writes.
     */

    if (space == current_space)
        return 0;


    uint64_t cr3 =
        space->pml4_physical &
        ADDRESS_SPACE_PAGE_MASK;


    __asm__ __volatile__(
        "mov %0, %%cr3"
        :
        : "r"(cr3)
        : "memory"
    );


    current_space =
        space;


    return 0;
}


/*
 * ============================================================
 * Current
 * ============================================================
 */

address_space_t *
address_space_current(void)
{
    return current_space;
}


/*
 * ============================================================
 * Map
 * ============================================================
 *
 * The VMM directly operates on the target PML4.
 *
 * No CR3 switch is required.
 *
 * ============================================================
 */

int address_space_map(
    address_space_t *space,
    uint64_t virtual_address,
    uint64_t physical_address,
    uint64_t flags)
{
    if (space == 0)
        return -1;


    if (space->pml4_physical == 0)
        return -1;


    return
        vmm_map_page_in_space(
            space->pml4_physical,
            virtual_address,
            physical_address,
            flags);
}


/*
 * ============================================================
 * Unmap
 * ============================================================
 */

int address_space_unmap(
    address_space_t *space,
    uint64_t virtual_address)
{
    if (space == 0)
        return -1;


    if (space->pml4_physical == 0)
        return -1;


    return
        vmm_unmap_page_in_space(
            space->pml4_physical,
            virtual_address);
}


/*
 * ============================================================
 * Shared kernel mappings
 * ============================================================
 *
 * A complete higher-half PML4 subtree is shared.  Pages added
 * later inside that subtree therefore stay visible in every
 * process address space without creating low-half mappings.
 *
 * ============================================================
 */

int address_space_share_kernel_mapping(
    uint64_t virtual_address
)
{
    for (uint64_t i = 0;
         i < ADDRESS_SPACE_MAX;
         i++)
    {
        if (!space_used[i])
            continue;

        if (vmm_share_kernel_mapping(
                spaces[i].pml4_physical,
                virtual_address) != 0)
        {
            serial_write_string(
                "AS: kernel mapping share FAILED\n"
            );

            return -1;
        }
    }

    return 0;
}


/*
 * ============================================================
 * A/B isolation self-test
 * ============================================================
 *
 * We deliberately DO NOT switch CR3 here.
 *
 * The current kernel address space remains active.
 *
 * A:
 *
 *     0x400000 -> frame A
 *
 * B:
 *
 *     0x400000 -> frame B
 *
 * Then verify:
 *
 *     A translation == frame A
 *     B translation == frame B
 *     frame A != frame B
 *
 * ============================================================
 */

static int address_space_isolation_test(void)
{
    const uint64_t test_virtual =
        0x0000000000400000ULL;


    serial_write_string(
        "AS: isolation self-test\n");


    /*
     * ========================================================
     * Create A
     * ========================================================
     */

    address_space_t *space_a =
        address_space_create();

    if (space_a == 0)
    {
        serial_write_string(
            "AS: create A FAILED\n");

        return -1;
    }


    /*
     * ========================================================
     * Create B
     * ========================================================
     */

    address_space_t *space_b =
        address_space_create();

    if (space_b == 0)
    {
        serial_write_string(
            "AS: create B FAILED\n");

        address_space_destroy(
            space_a);

        return -1;
    }


    /*
     * ========================================================
     * Allocate two different physical frames
     * ========================================================
     */

    uint64_t frame_a =
        pmm_alloc_page();

    uint64_t frame_b =
        pmm_alloc_page();

    if (frame_a == 0 ||
        frame_b == 0 ||
        frame_a == frame_b)
    {
        serial_write_string(
            "AS: physical frame allocation FAILED\n");

        if (frame_a)
            pmm_free_page(frame_a);

        if (frame_b)
            pmm_free_page(frame_b);

        address_space_destroy(
            space_a);

        address_space_destroy(
            space_b);

        return -1;
    }


    /*
     * ========================================================
     * Map A
     * ========================================================
     */

    if (address_space_map(
            space_a,
            test_virtual,
            frame_a,
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE) != 0)
    {
        serial_write_string(
            "AS: map A FAILED\n");

        pmm_free_page(frame_a);
        pmm_free_page(frame_b);

        address_space_destroy(
            space_a);

        address_space_destroy(
            space_b);

        return -1;
    }


    /*
     * ========================================================
     * Map B
     * ========================================================
     */

    if (address_space_map(
            space_b,
            test_virtual,
            frame_b,
            VMM_PAGE_PRESENT |
            VMM_PAGE_WRITABLE) != 0)
    {
        serial_write_string(
            "AS: map B FAILED\n");

        address_space_unmap(
            space_a,
            test_virtual);

        pmm_free_page(frame_a);
        pmm_free_page(frame_b);

        address_space_destroy(
            space_a);

        address_space_destroy(
            space_b);

        return -1;
    }


    serial_write_string(
        "AS: A/B mappings created\n");


    /*
     * ========================================================
     * Verify A translation
     * ========================================================
     */

    uint64_t translated_a =
        vmm_virt_to_phys_in_space(
            space_a->pml4_physical,
            test_virtual);

    if (translated_a != frame_a)
    {
        serial_write_string(
            "AS: translation A FAILED\n");

        goto failure;
    }


    serial_write_string(
        "AS: translation A -> OK\n");


    /*
     * ========================================================
     * Verify B translation
     * ========================================================
     */

    uint64_t translated_b =
        vmm_virt_to_phys_in_space(
            space_b->pml4_physical,
            test_virtual);

    if (translated_b != frame_b)
    {
        serial_write_string(
            "AS: translation B FAILED\n");

        goto failure;
    }


    serial_write_string(
        "AS: translation B -> OK\n");


    /*
     * ========================================================
     * Verify isolation
     * ========================================================
     */

    if (translated_a ==
        translated_b)
    {
        serial_write_string(
            "AS: MEMORY ISOLATION FAILED\n");

        goto failure;
    }


    /*
     * ========================================================
     * Write different values to physical frames
     * ========================================================
     */

    volatile uint64_t *memory_a =
        (volatile uint64_t *)
        vmm_phys_to_virt(
            frame_a);


    volatile uint64_t *memory_b =
        (volatile uint64_t *)
        vmm_phys_to_virt(
            frame_b);


    if (memory_a == 0 ||
        memory_b == 0)
    {
        serial_write_string(
            "AS: Direct Map conversion FAILED\n");

        goto failure;
    }


    *memory_a =
        0xAAAAAAAAAAAAAAAAULL;

    *memory_b =
        0xBBBBBBBBBBBBBBBBULL;


    /*
     * A and B must contain different data.
     */

    if (*memory_a !=
        0xAAAAAAAAAAAAAAAAULL)
    {
        serial_write_string(
            "AS: frame A data FAILED\n");

        goto failure;
    }


    if (*memory_b !=
        0xBBBBBBBBBBBBBBBBULL)
    {
        serial_write_string(
            "AS: frame B data FAILED\n");

        goto failure;
    }


    if (*memory_a ==
        *memory_b)
    {
        serial_write_string(
            "AS: cross-frame leakage FAILED\n");

        goto failure;
    }


    serial_write_string(
        "AS: frame isolation -> OK\n");


    /*
     * ========================================================
     * Cleanup mappings
     * ========================================================
     */

    if (address_space_unmap(
            space_a,
            test_virtual) != 0)
    {
        serial_write_string(
            "AS: unmap A FAILED\n");

        goto failure_no_unmap;
    }


    if (address_space_unmap(
            space_b,
            test_virtual) != 0)
    {
        serial_write_string(
            "AS: unmap B FAILED\n");

        goto failure_no_unmap;
    }


    /*
     * ========================================================
     * Free physical frames
     * ========================================================
     */

    if (pmm_free_page(
            frame_a) != 0)
    {
        serial_write_string(
            "AS: free A FAILED\n");

        goto failure_destroy;
    }


    if (pmm_free_page(
            frame_b) != 0)
    {
        serial_write_string(
            "AS: free B FAILED\n");

        goto failure_destroy;
    }


    /*
     * ========================================================
     * Destroy A/B
     * ========================================================
     */

    if (address_space_destroy(
            space_a) != 0)
    {
        serial_write_string(
            "AS: destroy A FAILED\n");

        return -1;
    }


    if (address_space_destroy(
            space_b) != 0)
    {
        serial_write_string(
            "AS: destroy B FAILED\n");

        return -1;
    }


    serial_write_string(
        "AS: isolation self-test OK\n");


    return 0;


/*
 * ============================================================
 * Failure paths
 * ============================================================
 */

failure:

    address_space_unmap(
        space_a,
        test_virtual);

    address_space_unmap(
        space_b,
        test_virtual);


failure_no_unmap:

    pmm_free_page(frame_a);
    pmm_free_page(frame_b);


failure_destroy:

    address_space_destroy(
        space_a);

    address_space_destroy(
        space_b);

    return -1;
}


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

int address_space_init(void)
{
    uint64_t pml4_physical =
        get_current_cr3();


    uint64_t *current_pml4 =
        table_from_physical(
            pml4_physical);


    if (current_pml4 == 0)
    {
        serial_write_string(
            "AS: kernel PML4 unavailable\n");

        return -1;
    }


    kernel_space.pml4_physical =
        pml4_physical;


    current_space =
        &kernel_space;


    serial_write_string(
        "AS: kernel address space ready\n");


    /*
     * Run isolation test.
     */

    if (address_space_isolation_test() != 0)
    {
        serial_write_string(
            "AS: isolation self-test FAILED\n");

        /*
         * We never switched CR3 during the test,
         * so the kernel address space is still active.
         */

        current_space =
            &kernel_space;

        return -1;
    }


    return 0;
}
