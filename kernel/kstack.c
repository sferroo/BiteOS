#include "kstack.h"

#include "pmm.h"
#include "vmm.h"
#include "address_space.h"
#include "serial.h"


/*
 * ============================================================
 * Kernel Stack Manager
 * ============================================================
 *
 * Layout di ogni kernel stack:
 *
 *     +---------------------------+
 *     |       Stack pages         |
 *     |        4 x 4 KiB          |
 *     +---------------------------+
 *     |        Guard page         |
 *     |          4 KiB             |
 *     +---------------------------+
 *
 *
 * Virtual address:
 *
 *     KSTACK_BASE
 *          |
 *          v
 *     +-----------+
 *     | guard     |
 *     +-----------+
 *     | stack     |
 *     +-----------+
 *     | stack     |
 *     +-----------+
 *     | stack     |
 *     +-----------+
 *     | stack     |
 *     +-----------+
 *
 * ============================================================
 */


/*
 * ============================================================
 * Configuration
 * ============================================================
 *
 * KSTACK_MAX bounds the VA slot pool. Align with THREAD_MAX
 * (include/thread.h: 256): every thread owns one kernel stack,
 * and self-test / idle / AP bring-up allocate many stacks before
 * any reclaim. Monotonic slot bump (no freelist yet) — destroy
 * frees physical pages but does not return the VA slot; capacity
 * must therefore cover peak concurrent + churn under -smp CPU_MAX.
 * Exhaustion returns -1 with an explicit serial message (no panic).
 */

#define KSTACK_MAX 256ULL


/*
 * One slot contains:
 *
 *     1 guard page
 *     +
 *     KSTACK_PAGE_COUNT stack pages
 */

#define KSTACK_SLOT_SIZE \
    ((KSTACK_PAGE_COUNT + 1ULL) * KSTACK_PAGE_SIZE)


/*
 * ============================================================
 * Global state
 * ============================================================
 */

static int kstack_ready = 0;


/*
 * Next virtual slot.
 *
 * For now slots are allocated monotonically.
 * Slot reuse can be added later once the basic manager
 * is completely stable.
 */

static uint64_t next_stack_slot = 0;


/*
 * ============================================================
 * Internal helpers
 * ============================================================
 */

static uint64_t kstack_virtual_base(
    uint64_t slot
)
{
    return
        KSTACK_BASE +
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
 * Create kernel stack
 * ============================================================
 */

int kstack_create(
    kernel_stack_t *stack
)
{
    if (!kstack_ready)
    {
        serial_write_string(
            "KSTACK: manager not initialized\n"
        );

        return -1;
    }


    if (stack == 0)
    {
        serial_write_string(
            "KSTACK: NULL descriptor\n"
        );

        return -1;
    }


    /*
     * ========================================================
     * Find virtual slot
     * ========================================================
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
        kstack_virtual_base(
            slot
        );


    /*
     * ========================================================
     * Virtual layout
     * ========================================================
     */

    /*
     * First page is the guard page.
     */

    uint64_t guard_page =
        base;


    /*
     * Stack starts immediately after guard page.
     */

    uint64_t stack_base =
        base +
        KSTACK_PAGE_SIZE;


    /*
     * Stack top is one byte past the last stack page.
     */

    uint64_t stack_top =
        stack_base +
        KSTACK_SIZE;


    /*
     * ========================================================
     * Initialize descriptor
     * ========================================================
     */

    stack->virtual_base =
        stack_base;

    stack->virtual_top =
        stack_top;

    stack->guard_page =
        guard_page;

    stack->page_count =
        KSTACK_PAGE_COUNT;

    stack->active =
        0;


    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        stack->physical_pages[i] =
            0;
    }


    /*
     * ========================================================
     * Allocate physical pages
     * ========================================================
     */

    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        uint64_t physical =
            pmm_alloc_page();


        if (physical == 0)
        {
            serial_write_string(
                "KSTACK: physical allocation FAILED\n"
            );


            /*
             * Free pages already allocated.
             */

            for (
                uint64_t j = 0;
                j < i;
                j++
            )
            {
                if (
                    stack->physical_pages[j] != 0
                )
                {
                    pmm_free_page(
                        stack->physical_pages[j]
                    );

                    stack->physical_pages[j] =
                        0;
                }
            }


            stack->virtual_base = 0;
            stack->virtual_top = 0;
            stack->guard_page = 0;
            stack->page_count = 0;
            stack->active = 0;

            return -1;
        }


        stack->physical_pages[i] =
            physical;
    }


    /*
     * ========================================================
     * Map stack pages
     * ========================================================
     *
     * Stack permissions:
     *
     *     PRESENT
     *     WRITABLE
     *     NX
     *
     * NX is important because kernel stacks must not be
     * executable memory.
     */

    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        uint64_t virtual_address =
            stack_base +
            (i * KSTACK_PAGE_SIZE);


        uint64_t physical =
            stack->physical_pages[i];


        if (
            vmm_map_kernel_page(
                virtual_address,
                physical,
                VMM_PAGE_PRESENT |
                VMM_PAGE_WRITABLE |
                VMM_PAGE_NX
            ) != 0
        )
        {
            serial_write_string(
                "KSTACK: virtual mapping FAILED\n"
            );


            /*
             * Unmap pages already mapped.
             */

            for (
                uint64_t j = 0;
                j < i;
                j++
            )
            {
                uint64_t mapped_address =
                    stack_base +
                    (j * KSTACK_PAGE_SIZE);


                if (
                    vmm_unmap_kernel_page(
                        mapped_address
                    ) != 0
                )
                {
                    serial_write_string(
                        "KSTACK: cleanup unmap FAILED\n"
                    );
                }
            }


            /*
             * Free every physical page.
             */

            for (
                uint64_t j = 0;
                j < KSTACK_PAGE_COUNT;
                j++
            )
            {
                if (
                    stack->physical_pages[j] != 0
                )
                {
                    if (
                        pmm_free_page(
                            stack->physical_pages[j]
                        ) != 0
                    )
                    {
                        serial_write_string(
                            "KSTACK: cleanup physical free FAILED\n"
                        );
                    }

                    stack->physical_pages[j] =
                        0;
                }
            }


            stack->virtual_base = 0;
            stack->virtual_top = 0;
            stack->guard_page = 0;
            stack->page_count = 0;
            stack->active = 0;

            return -1;
        }
    }


    /*
     * ========================================================
     * Share kernel stack mappings
     * ========================================================
     *
     * Address spaces created before this stack do not yet own
     * its PML4 subtree.  Share the subtree, not an identity
     * mapping: all future KSTACK pages in this region are then
     * visible from every process CR3.
     */

    if (
        address_space_share_kernel_mapping(
            stack_base
        ) != 0
    )
    {
        serial_write_string(
            "KSTACK: kernel mapping share FAILED\n"
        );

        for (
            uint64_t i = 0;
            i < KSTACK_PAGE_COUNT;
            i++
        )
        {
            uint64_t virtual_address =
                stack_base +
                (i * KSTACK_PAGE_SIZE);

            vmm_unmap_kernel_page(
                virtual_address
            );
        }

        for (
            uint64_t i = 0;
            i < KSTACK_PAGE_COUNT;
            i++
        )
        {
            if (stack->physical_pages[i] != 0)
            {
                pmm_free_page(
                    stack->physical_pages[i]
                );

                stack->physical_pages[i] =
                    0;
            }
        }

        stack->virtual_base = 0;
        stack->virtual_top = 0;
        stack->guard_page = 0;
        stack->page_count = 0;
        stack->active = 0;

        return -1;
    }


    /*
     * ========================================================
     * Guard page verification
     * ========================================================
     *
     * We do not map the guard page.
     */

    if (
        vmm_virt_to_phys(
            guard_page
        ) != 0
    )
    {
        serial_write_string(
            "KSTACK: guard page unexpectedly mapped\n"
        );


        /*
         * Roll back stack mappings.
         */

        for (
            uint64_t i = 0;
            i < KSTACK_PAGE_COUNT;
            i++
        )
        {
            uint64_t virtual_address =
                stack_base +
                (i * KSTACK_PAGE_SIZE);


            vmm_unmap_kernel_page(
                virtual_address
            );
        }


        /*
         * Free physical pages.
         */

        for (
            uint64_t i = 0;
            i < KSTACK_PAGE_COUNT;
            i++
        )
        {
            if (
                stack->physical_pages[i] != 0
            )
            {
                pmm_free_page(
                    stack->physical_pages[i]
                );

                stack->physical_pages[i] =
                    0;
            }
        }


        stack->virtual_base = 0;
        stack->virtual_top = 0;
        stack->guard_page = 0;
        stack->page_count = 0;
        stack->active = 0;

        return -1;
    }


    /*
     * ========================================================
     * Stack is ready
     * ========================================================
     */

    stack->active =
        1;


    serial_write_string(
        "KSTACK: created\n"
    );


    return 0;
}


/*
 * ============================================================
 * Destroy kernel stack
 * ============================================================
 */

int kstack_destroy(
    kernel_stack_t *stack
)
{
    /*
     * ========================================================
     * Validate descriptor
     * ========================================================
     */

    if (stack == 0)
    {
        serial_write_string(
            "KSTACK: destroy NULL descriptor\n"
        );

        return -1;
    }


    if (!stack->active)
    {
        serial_write_string(
            "KSTACK: destroy inactive stack\n"
        );

        return -1;
    }


    serial_write_string(
        "KSTACK: destroy begin\n"
    );


    /*
     * ========================================================
     * Unmap stack pages
     * ========================================================
     */

    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        uint64_t virtual_address =
            stack->virtual_base +
            (i * KSTACK_PAGE_SIZE);


        serial_write_string(
            "KSTACK: unmapping page\n"
        );


        if (
            vmm_unmap_kernel_page(
                virtual_address
            ) != 0
        )
        {
            serial_write_string(
                "KSTACK: unmap FAILED\n"
            );

            return -1;
        }
    }


    serial_write_string(
        "KSTACK: all pages unmapped\n"
    );


    /*
     * ========================================================
     * Free physical pages
     * ========================================================
     */

    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        uint64_t physical =
            stack->physical_pages[i];


        if (physical == 0)
            continue;


        serial_write_string(
            "KSTACK: freeing physical page\n"
        );


        if (
            pmm_free_page(
                physical
            ) != 0
        )
        {
            serial_write_string(
                "KSTACK: physical free FAILED\n"
            );

            return -1;
        }


        stack->physical_pages[i] =
            0;
    }


    /*
     * ========================================================
     * Clear descriptor
     * ========================================================
     */

    stack->virtual_base =
        0;

    stack->virtual_top =
        0;

    stack->guard_page =
        0;

    stack->page_count =
        0;

    stack->active =
        0;


    serial_write_string(
        "KSTACK: destroyed\n"
    );


    return 0;
}


/*
 * ============================================================
 * Get stack top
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
 * Self-test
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
     * Initialize descriptors defensively.
     */

    stack_a.virtual_base = 0;
    stack_a.virtual_top = 0;
    stack_a.guard_page = 0;
    stack_a.page_count = 0;
    stack_a.active = 0;


    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        stack_a.physical_pages[i] =
            0;
    }


    stack_b.virtual_base = 0;
    stack_b.virtual_top = 0;
    stack_b.guard_page = 0;
    stack_b.page_count = 0;
    stack_b.active = 0;


    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        stack_b.physical_pages[i] =
            0;
    }


    /*
     * ========================================================
     * Create A
     * ========================================================
     */

    if (
        kstack_create(
            &stack_a
        ) != 0
    )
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
     * ========================================================
     * Create B
     * ========================================================
     */

    if (
        kstack_create(
            &stack_b
        ) != 0
    )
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
     * ========================================================
     * Virtual isolation
     * ========================================================
     */

    if (
        stack_a.virtual_base ==
        stack_b.virtual_base
    )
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
     * ========================================================
     * Physical isolation
     * ========================================================
     */

    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        for (
            uint64_t j = 0;
            j < KSTACK_PAGE_COUNT;
            j++
        )
        {
            if (
                stack_a.physical_pages[i] ==
                stack_b.physical_pages[j]
            )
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
     * ========================================================
     * Guard page
     * ========================================================
     */

    if (
        vmm_virt_to_phys(
            stack_a.guard_page
        ) != 0
    )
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
     * ========================================================
     * Stack mapping verification
     * ========================================================
     */

    for (
        uint64_t i = 0;
        i < KSTACK_PAGE_COUNT;
        i++
    )
    {
        uint64_t virtual_address =
            stack_a.virtual_base +
            (i * KSTACK_PAGE_SIZE);


        if (
            vmm_virt_to_phys(
                virtual_address
            ) !=
            stack_a.physical_pages[i]
        )
        {
            serial_write_string(
                "KSTACK: mapping verification FAILED\n"
            );

            goto failure;
        }
    }


    serial_write_string(
        "KSTACK: mapping verification -> OK\n"
    );


    /*
     * ========================================================
     * RSP initialization
     * ========================================================
     */

    if (
        kstack_top(
            &stack_a
        ) !=
        stack_a.virtual_top
    )
    {
        serial_write_string(
            "KSTACK: RSP initialization FAILED\n"
        );

        goto failure;
    }


    if (
        kstack_top(
            &stack_a
        ) == 0
    )
    {
        serial_write_string(
            "KSTACK: invalid RSP -> FAILED\n"
        );

        goto failure;
    }


    serial_write_string(
        "KSTACK: RSP initialization -> OK\n"
    );


    /*
     * ========================================================
     * Cleanup A
     * ========================================================
     */

    if (
        kstack_destroy(
            &stack_a
        ) != 0
    )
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
     * ========================================================
     * Verify A is completely destroyed
     * ========================================================
     */

    if (
        stack_a.active != 0
    )
    {
        serial_write_string(
            "KSTACK: descriptor A still active\n"
        );

        goto failure_b;
    }


    if (
        stack_a.virtual_base != 0 ||
        stack_a.virtual_top != 0 ||
        stack_a.guard_page != 0
    )
    {
        serial_write_string(
            "KSTACK: descriptor A cleanup FAILED\n"
        );

        goto failure_b;
    }


    serial_write_string(
        "KSTACK: descriptor cleanup A -> OK\n"
    );


    /*
     * ========================================================
     * Cleanup B
     * ========================================================
     */

    if (
        kstack_destroy(
            &stack_b
        ) != 0
    )
    {
        serial_write_string(
            "KSTACK: cleanup B FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "KSTACK: cleanup B -> OK\n"
    );


    /*
     * ========================================================
     * Verify B is completely destroyed
     * ========================================================
     */

    if (
        stack_b.active != 0
    )
    {
        serial_write_string(
            "KSTACK: descriptor B still active\n"
        );

        return -1;
    }


    serial_write_string(
        "KSTACK: descriptor cleanup B -> OK\n"
    );


    /*
     * ========================================================
     * Final result
     * ========================================================
     */

    serial_write_string(
        "KSTACK: self-test OK\n"
    );


    return 0;


/*
 * ============================================================
 * Failure path
 * ============================================================
 */

failure:

    if (
        stack_a.active
    )
    {
        kstack_destroy(
            &stack_a
        );
    }


failure_b:

    if (
        stack_b.active
    )
    {
        kstack_destroy(
            &stack_b
        );
    }


    serial_write_string(
        "KSTACK: self-test FAILED\n"
    );


    return -1;
}
