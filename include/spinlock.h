#ifndef SPINLOCK_H
#define SPINLOCK_H

#include <stdint.h>

#include "atomic.h"


/*
 * ============================================================
 * BiteOS Spinlock
 * ============================================================
 *
 * SMP-safe low-level lock.
 *
 * state:
 *     0 = unlocked
 *     1 = locked
 *
 * Acquisition uses atomic compare-and-exchange.
 */


/*
 * ============================================================
 * Type / initializer
 * ============================================================
 */

typedef struct
{
    atomic_u32_t state;
} spinlock_t;

#define SPINLOCK_INITIALIZER \
    { { .value = 0U } }


/*
 * ============================================================
 * Initialization / state
 * ============================================================
 */

static inline void spinlock_init(spinlock_t *lock)
{
    atomic_store_u32(
        &lock->state,
        0U
    );
}

static inline int spinlock_is_locked(
    const spinlock_t *lock)
{
    return atomic_load_u32(&lock->state) != 0U;
}


/*
 * ============================================================
 * CPU pause
 * ============================================================
 */

static inline void spinlock_pause(void)
{
    __asm__ __volatile__(
        "pause"
        :
        :
        : "memory"
    );
}


/*
 * ============================================================
 * Trylock
 * ============================================================
 *
 * Returns:
 *     0  = acquired
 *    -1  = busy
 */

static inline int spin_trylock(spinlock_t *lock)
{
    uint32_t previous =
        atomic_compare_exchange_u32(
            &lock->state,
            0U,
            1U
        );

    return previous == 0U ? 0 : -1;
}


/*
 * ============================================================
 * Lock
 * ============================================================
 *
 * The fast path performs one CAS.
 *
 * Once another CPU owns the lock, the waiter uses ordinary
 * atomic loads plus PAUSE instead of continuously issuing
 * locked RMW operations.
 */

static inline void spin_lock(spinlock_t *lock)
{
    for (;;)
    {
        if (spin_trylock(lock) == 0)
        {
            return;
        }

        while (atomic_load_u32(&lock->state) != 0U)
        {
            spinlock_pause();
        }
    }
}


/*
 * ============================================================
 * Unlock
 * ============================================================
 *
 * x86 has strong store ordering. The compiler barrier prevents
 * protected memory operations from being moved after release.
 */

static inline void spin_unlock(spinlock_t *lock)
{
    atomic_compiler_barrier();

    atomic_store_u32(
        &lock->state,
        0U
    );
}


/*
 * ============================================================
 * RFLAGS
 * ============================================================
 */

static inline uint64_t spinlock_read_rflags(void)
{
    uint64_t flags;

    __asm__ __volatile__(
        "pushfq\n"
        "popq %0"
        : "=r"(flags)
        :
        : "memory"
    );

    return flags;
}


/*
 * ============================================================
 * IRQ-safe locking
 * ============================================================
 *
 * Save the current interrupt state, disable maskable
 * interrupts, then acquire the lock.
 *
 * The saved flags are returned to the caller.
 */

static inline uint64_t spin_lock_irqsave(
    spinlock_t *lock)
{
    uint64_t flags =
        spinlock_read_rflags();

    __asm__ __volatile__(
        "cli"
        :
        :
        : "memory"
    );

    spin_lock(lock);

    return flags;
}


/*
 * Restore the exact interrupt state that existed before
 * spin_lock_irqsave().
 */

static inline void spin_unlock_irqrestore(
    spinlock_t *lock,
    uint64_t flags)
{
    spin_unlock(lock);

    __asm__ __volatile__(
        "pushq %0\n"
        "popfq"
        :
        : "r"(flags)
        : "memory"
    );
}


/*
 * ============================================================
 * Self-test
 * ============================================================
 */

int spinlock_self_test(void);

#endif