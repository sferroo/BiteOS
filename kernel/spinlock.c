#include <stdint.h>

#include "spinlock.h"
#include "serial.h"


/*
 * ============================================================
 * Failure helper
 * ============================================================
 */

static int spinlock_test_fail(
    const char *message)
{
    serial_write_string(message);
    return -1;
}


/*
 * ============================================================
 * Spinlock self-test
 * ============================================================
 *
 * This phase is intentionally deterministic on CPU0.
 *
 * Real inter-CPU contention will be tested after AP startup.
 */

int spinlock_self_test(void)
{
    serial_write_string(
        "[SPINLOCK] self-test start\n"
    );


    /*
     * ========================================================
     * Initialization
     * ========================================================
     */

    spinlock_t lock;

    spinlock_init(&lock);

    if (spinlock_is_locked(&lock))
    {
        return spinlock_test_fail(
            "[SPINLOCK] init FAILED\n"
        );
    }


    /*
     * ========================================================
     * Trylock
     * ========================================================
     */

    if (spin_trylock(&lock) != 0)
    {
        return spinlock_test_fail(
            "[SPINLOCK] trylock acquire FAILED\n"
        );
    }

    if (!spinlock_is_locked(&lock))
    {
        return spinlock_test_fail(
            "[SPINLOCK] acquired state FAILED\n"
        );
    }


    /*
     * ========================================================
     * Trylock must fail while held
     * ========================================================
     */

    if (spin_trylock(&lock) == 0)
    {
        return spinlock_test_fail(
            "[SPINLOCK] trylock re-acquire FAILED\n"
        );
    }


    /*
     * ========================================================
     * Unlock
     * ========================================================
     */

    spin_unlock(&lock);

    if (spinlock_is_locked(&lock))
    {
        return spinlock_test_fail(
            "[SPINLOCK] unlock FAILED\n"
        );
    }


    /*
     * ========================================================
     * Normal lock / unlock
     * ========================================================
     */

    spin_lock(&lock);

    if (!spinlock_is_locked(&lock))
    {
        return spinlock_test_fail(
            "[SPINLOCK] lock FAILED\n"
        );
    }

    spin_unlock(&lock);

    if (spinlock_is_locked(&lock))
    {
        return spinlock_test_fail(
            "[SPINLOCK] normal unlock FAILED\n"
        );
    }


    /*
     * ========================================================
     * IRQ save / restore
     * ========================================================
     *
     * Only IF is part of the contract here.
     *
     * We verify:
     *
     *     saved IF == original IF
     *     IF == 0 while lock is held
     *     restored IF == original IF
     *
     * We intentionally do NOT compare the complete RFLAGS
     * register. The IRQ-safe spinlock contract concerns the
     * interrupt-enable state, not every architectural flag.
     */

    uint64_t before =
        spinlock_read_rflags();

    uint64_t before_if =
        before & (1ULL << 9);

    uint64_t saved =
        spin_lock_irqsave(&lock);

    if (!spinlock_is_locked(&lock))
    {
        return spinlock_test_fail(
            "[SPINLOCK] irqsave acquire FAILED\n"
        );
    }

    uint64_t during =
        spinlock_read_rflags();

    if ((during & (1ULL << 9)) != 0ULL)
    {
        spin_unlock_irqrestore(
            &lock,
            saved
        );

        return spinlock_test_fail(
            "[SPINLOCK] irqsave did not disable IRQs\n"
        );
    }

    uint64_t saved_if =
        saved & (1ULL << 9);

    if (saved_if != before_if)
    {
        spin_unlock_irqrestore(
            &lock,
            saved
        );

        return spinlock_test_fail(
            "[SPINLOCK] saved IF mismatch\n"
        );
    }


    /*
     * ========================================================
     * Restore
     * ========================================================
     */

    spin_unlock_irqrestore(
        &lock,
        saved
    );


    /*
     * ========================================================
     * Final state
     * ========================================================
     */

    if (spinlock_is_locked(&lock))
    {
        return spinlock_test_fail(
            "[SPINLOCK] final lock state FAILED\n"
        );
    }

    uint64_t after =
        spinlock_read_rflags();

    uint64_t after_if =
        after & (1ULL << 9);

    if (after_if != before_if)
    {
        return spinlock_test_fail(
            "[SPINLOCK] IRQ state restore FAILED\n"
        );
    }


    serial_write_string(
        "[SPINLOCK] self-test PASS\n"
    );

    return 0;
}