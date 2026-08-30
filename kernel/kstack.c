#include "kstack.h"

#include "pmm.h"
#include "vmm.h"
#include "serial.h"


/*
 * ============================================================
 * Internal configuration
 * ============================================================
 */

#define KSTACK_MAX 32ULL


/*
 * Each stack occupies:
 *
 *     guard page + 4 stack pages
 *
 * = 5 pages total.
 */

#define KSTACK_SLOT_SIZE \
    ((KSTACK_PAGE_COUNT + 1ULL) * KSTACK_PAGE_SIZE)


/*
 * ============================================================
 * Global state
 * ============================================================
 */

static int kstack_ready = 0;

static uint64_t next_stack_slot = 0;


/*
 * ============================================================
 * Address calculation
 * ============================================================
 */

static uint64_t kstack_virtual_base(uint64_t slot)
{
    return KSTACK_BASE +
           (slot * KSTACK_SLOT_SIZE);
}


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

int kstack_init(void)
{
    kstack_ready = 0;
    next_stack_slot = 0;

    kstack_ready = 1;

    serial_write_string(
        "Kernel Stack Manager pronto\n"
    );

    return 0;
}


/*
 * ============================================================
 * Create stack
 * ============================================================
 */

int kstack_create(kernel_stack_t *stack)
{
    if (!kstack_ready)
        return -1;

    if (stack == 0)
        return -1;

    /*
     * Find next virtual slot.
     */
    if (next_stack_slot >= KSTACK_MAX)
    {
        serial_write_string(
            "KSTACK: stack limit reached\n"
        );

        return -1;
    }

    uint64_t slot =
        next_stack_slot++;

    uint64_t base =
        kstack_virtual_base(slot);

    /*
     * Guard page is the first page.
     *
     * It remains completely unmapped.
     */
    uint64_t guard =
        base;


    /*
     * Stack starts after guard page.
     */
    uint64_t stack_base =
        base + KSTACK_PAGE_SIZE;

    uint64_t stack_top =
        stack_base + KSTACK_SIZE;


    /*
     * Clear descriptor.
     */
    stack->virtual_base =
        stack_base;

    stack->virtual_top =
        stack_top;

    stack->guard_page =
        guard;

    stack->page_count =
        KSTACK_PAGE_COUNT;

    stack->active = 0;


    for (uint64_t i = 0;
         i < KSTACK_PAGE_COUNT;
         i++)
    {
        stack->physical_pages[i] = 0;
    }


    /*
     * Allocate physical pages.
     */
    for (uint64_t i = 0;
         i < KSTACK_PAGE_COUNT;
         i++)
    {
        uint64_t physical =
            pmm_alloc_page();

        if (physical == 0)
        {
            serial_write_string(
                "KSTACK: physical allocation FAILED\n"
            );

            /*
             * Cleanup already allocated pages.
             */
            for (uint64_t j = 0;
                 j < i;
                 j++)
            {
                if (stack->physical_pages[j] != 0)
                {
                    pmm_free_page(
                        stack->physical_pages[j]
                    );

                    stack->physical_pages[j] = 0;
                }
            }

            return -1;
        }

        stack->physical_pages[i] =
            physical;
    }


    /*
     * Map each stack page.
     *
     * Kernel stack:
     *
     * PRESENT
     * WRITABLE
     *
     * NX is intentionally enabled because
     * the stack must never contain executable code.
     */
    for (uint64_t i = 0;
         i < KSTACK_PAGE_COUNT;
         i++)
    {
        uint64_t virtual_address =
            stack_base +
            (i * KSTACK_PAGE_SIZE);

        int result =
            vmm_map_page(
                virtual_address,
                stack->physical_pages[i],
                VMM_PAGE_PRESENT |
                VMM_PAGE_WRITABLE |
                VMM_PAGE_NX
            );

        if (result != 0)
        {
            serial_write_string(
                "KSTACK: virtual mapping FAILED\n"
            );

            /*
             * Unmap pages already mapped.
             */
            for (uint64_t j = 0;
                 j < i;
                 j++)
            {
                uint64_t mapped_address =
                    stack_base +
                    (j * KSTACK_PAGE_SIZE);

                vmm_unmap_page(
                    mapped_address
                );
            }

            /*
             * Free all physical pages.
             */
            for (uint64_t j = 0;
                 j < KSTACK_PAGE_COUNT;
                 j++)
            {
                if (stack->physical_pages[j] != 0)
                {
                    pmm_free_page(
                        stack->physical_pages[j]
                    );

                    stack->physical_pages[j] = 0;
                }
            }

            return -1;
        }
    }


    stack->active = 1;

    serial_write_string(
        "KSTACK: created\n"
    );

    return 0;
}


/*
 * ============================================================
 * Destroy stack
 * ============================================================
 */

int kstack_destroy(kernel_stack_t *stack)
{
    if (stack == 0)
        return -1;

    if (!stack->active)
        return -1;


    /*
     * Unmap stack pages.
     */
    for (uint64_t i = 0;
         i < KSTACK_PAGE_COUNT;
         i++)
    {
        uint64_t virtual_address =
            stack->virtual_base +
            (i * KSTACK_PAGE_SIZE);

        if (vmm_unmap_page(
                virtual_address) != 0)
        {
            serial_write_string(
                "KSTACK: unmap FAILED\n"
            );

            return -1;
        }
    }


    /*
     * Release physical pages.
     */
    for (uint64_t i = 0;
         i < KSTACK_PAGE_COUNT;
         i++)
    {
        if (stack->physical_pages[i] != 0)
        {
            if (pmm_free_page(
                    stack->physical_pages[i]) != 0)
            {
                serial_write_string(
                    "KSTACK: physical free FAILED\n"
                );

                return -1;
            }

            stack->physical_pages[i] = 0;
        }
    }


    stack->virtual_base = 0;
    stack->virtual_top = 0;
    stack->guard_page = 0;
    stack->page_count = 0;
    stack->active = 0;


    serial_write_string(
        "KSTACK: destroyed\n"
    );

    return 0;
}


/*
 * ============================================================
 * Stack top
 * ============================================================
 */

uint64_t kstack_top(
    const kernel_stack_t *stack
)
{
    if (stack == 0)
        return 0;

    if (!stack->active)
        return 0;

    return stack->virtual_top;
}


/*
 * ============================================================
 * Self test
 * ============================================================
 */

int kstack_self_test(void)
{
    serial_write_string(
        "KSTACK: self-test\n"
    );


    kernel_stack_t stack_a;
    kernel_stack_t stack_b;


    /*
     * --------------------------------------------------------
     * Create A
     * --------------------------------------------------------
     */

    if (kstack_create(
            &stack_a) != 0)
    {
        serial_write_string(
            "KSTACK: allocation A FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "KSTACK: allocation A -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Create B
     * --------------------------------------------------------
     */

    if (kstack_create(
            &stack_b) != 0)
    {
        serial_write_string(
            "KSTACK: allocation B FAILED\n"
        );

        kstack_destroy(
            &stack_a
        );

        return -1;
    }

    serial_write_string(
        "KSTACK: allocation B -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Virtual isolation
     * --------------------------------------------------------
     */

    if (stack_a.virtual_base ==
        stack_b.virtual_base)
    {
        serial_write_string(
            "KSTACK: virtual isolation FAILED\n"
        );

        goto failure;
    }

    serial_write_string(
        "KSTACK: virtual isolation -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Physical isolation
     * --------------------------------------------------------
     */

    for (uint64_t i = 0;
         i < KSTACK_PAGE_COUNT;
         i++)
    {
        for (uint64_t j = 0;
             j < KSTACK_PAGE_COUNT;
             j++)
        {
            if (stack_a.physical_pages[i] ==
                stack_b.physical_pages[j])
            {
                serial_write_string(
                    "KSTACK: physical isolation FAILED\n"
                );

                goto failure;
            }
        }
    }

    serial_write_string(
        "KSTACK: physical isolation -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Guard page
     * --------------------------------------------------------
     *
     * The guard page must not be mapped.
     */

    if (vmm_virt_to_phys(
            stack_a.guard_page) != 0)
    {
        serial_write_string(
            "KSTACK: guard page FAILED\n"
        );

        goto failure;
    }

    serial_write_string(
        "KSTACK: guard page -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * RSP initialization
     * --------------------------------------------------------
     */

    if (kstack_top(
            &stack_a) !=
        stack_a.virtual_top)
    {
        serial_write_string(
            "KSTACK: RSP initialization FAILED\n"
        );

        goto failure;
    }

    serial_write_string(
        "KSTACK: RSP initialization -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Cleanup A
     * --------------------------------------------------------
     */

    if (kstack_destroy(
            &stack_a) != 0)
    {
        serial_write_string(
            "KSTACK: cleanup A FAILED\n"
        );

        goto failure_b;
    }

    serial_write_string(
        "KSTACK: cleanup A -> OK\n"
    );


    /*
     * --------------------------------------------------------
     * Cleanup B
     * --------------------------------------------------------
     */

    if (kstack_destroy(
            &stack_b) != 0)
    {
        serial_write_string(
            "KSTACK: cleanup B FAILED\n"
        );

        return -1;
    }

    serial_write_string(
        "KSTACK: cleanup B -> OK\n"
    );


    serial_write_string(
        "KSTACK: self-test OK\n"
    );

    return 0;


failure:
    kstack_destroy(
        &stack_a
    );

failure_b:
    kstack_destroy(
        &stack_b
    );

    serial_write_string(
        "KSTACK: self-test FAILED\n"
    );

    return -1;
}