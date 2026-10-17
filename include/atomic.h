#ifndef ATOMIC_H
#define ATOMIC_H

#include <stdint.h>

/*
 * ========================================================
 * BiteOS Atomic Subsystem
 * ========================================================
 *
 * x86-64 atomic primitives.
 *
 * Design goals:
 *
 *  - freestanding
 *  - no libc
 *  - no SSE/MMX
 *  - minimal instruction overhead
 *  - explicit memory ordering
 *  - suitable for SMP
 *
 * The scheduler and synchronization layer must use
 * these interfaces instead of embedding atomic assembly.
 */


/*
 * ========================================================
 * Atomic types
 * ========================================================
 */

typedef struct
{
    volatile uint64_t value;
} atomic_u64_t;


typedef struct
{
    volatile uint32_t value;
} atomic_u32_t;


/*
 * ========================================================
 * Compiler / CPU memory barriers
 * ========================================================
 *
 * "memory" prevents the compiler from moving memory
 * operations across the barrier.
 *
 * The CPU instruction provides the corresponding
 * hardware ordering.
 */


/*
 * Full memory barrier
 */
static inline void atomic_mb(void)
{
    __asm__ __volatile__(
        "mfence"
        :
        :
        : "memory"
    );
}


/*
 * Read memory barrier
 */
static inline void atomic_rmb(void)
{
    __asm__ __volatile__(
        "lfence"
        :
        :
        : "memory"
    );
}


/*
 * Write memory barrier
 */
static inline void atomic_wmb(void)
{
    __asm__ __volatile__(
        "sfence"
        :
        :
        : "memory"
    );
}


/*
 * Compiler-only barrier.
 *
 * Useful when CPU hardware ordering is already guaranteed
 * by another instruction.
 */
static inline void atomic_compiler_barrier(void)
{
    __asm__ __volatile__(
        ""
        :
        :
        : "memory"
    );
}


/*
 * ========================================================
 * 64-bit LOAD
 * ========================================================
 */

static inline uint64_t atomic_load_u64(
    const atomic_u64_t *atomic)
{
    uint64_t value;

    __asm__ __volatile__(
        "movq %1, %0"
        : "=r"(value)
        : "m"(atomic->value)
        : "memory"
    );

    return value;
}


/*
 * ========================================================
 * 64-bit STORE
 * ========================================================
 */

static inline void atomic_store_u64(
    atomic_u64_t *atomic,
    uint64_t value)
{
    __asm__ __volatile__(
        "movq %1, %0"
        : "=m"(atomic->value)
        : "r"(value)
        : "memory"
    );
}


/*
 * ========================================================
 * 64-bit EXCHANGE
 * ========================================================
 *
 * xchg with a memory operand is implicitly atomic on x86.
 *
 * Returns the previous value.
 */

static inline uint64_t atomic_exchange_u64(
    atomic_u64_t *atomic,
    uint64_t value)
{
    __asm__ __volatile__(
        "xchgq %0, %1"
        : "+r"(value),
          "+m"(atomic->value)
        :
        : "memory"
    );

    return value;
}


/*
 * ========================================================
 * 64-bit FETCH ADD
 * ========================================================
 *
 * Atomically:
 *
 *     old = value
 *     value += increment
 *
 * Returns old.
 */

static inline uint64_t atomic_fetch_add_u64(
    atomic_u64_t *atomic,
    uint64_t increment)
{
    __asm__ __volatile__(
        "lock xaddq %0, %1"
        : "+r"(increment),
          "+m"(atomic->value)
        :
        : "memory"
    );

    return increment;
}


/*
 * ========================================================
 * 64-bit FETCH SUB
 * ========================================================
 *
 * Atomically:
 *
 *     old = value
 *     value -= decrement
 *
 * Returns old.
 */

static inline uint64_t atomic_fetch_sub_u64(
    atomic_u64_t *atomic,
    uint64_t decrement)
{
    decrement = (uint64_t)(0ULL - decrement);

    __asm__ __volatile__(
        "lock xaddq %0, %1"
        : "+r"(decrement),
          "+m"(atomic->value)
        :
        : "memory"
    );

    return decrement;
}


/*
 * ========================================================
 * 64-bit COMPARE EXCHANGE
 * ========================================================
 *
 * Atomically:
 *
 *     if (*value == expected)
 *         *value = desired
 *
 * Returns the value that was present before the operation.
 *
 * Success:
 *
 *     returned == expected
 *
 * Failure:
 *
 *     returned != expected
 */

static inline uint64_t atomic_compare_exchange_u64(
    atomic_u64_t *atomic,
    uint64_t expected,
    uint64_t desired)
{
    uint64_t previous;

    __asm__ __volatile__(
        "lock cmpxchgq %2, %1"
        : "=a"(previous),
          "+m"(atomic->value)
        : "r"(desired),
          "0"(expected)
        : "memory"
    );

    return previous;
}


/*
 * ========================================================
 * 64-bit FETCH AND
 * ========================================================
 *
 * Atomically:
 *
 *     old = value
 *     value &= mask
 *
 * Returns old.
 */

static inline uint64_t atomic_fetch_and_u64(
    atomic_u64_t *atomic,
    uint64_t mask)
{
    uint64_t old = atomic_load_u64(atomic);

    for (;;)
    {
        uint64_t prev = atomic_compare_exchange_u64(
            atomic,
            old,
            old & mask
        );

        if (prev == old)
        {
            return old;
        }

        old = prev;
    }
}


/*
 * ========================================================
 * 32-bit LOAD
 * ========================================================
 */

static inline uint32_t atomic_load_u32(
    const atomic_u32_t *atomic)
{
    uint32_t value;

    __asm__ __volatile__(
        "movl %1, %0"
        : "=r"(value)
        : "m"(atomic->value)
        : "memory"
    );

    return value;
}


/*
 * ========================================================
 * 32-bit STORE
 * ========================================================
 */

static inline void atomic_store_u32(
    atomic_u32_t *atomic,
    uint32_t value)
{
    __asm__ __volatile__(
        "movl %1, %0"
        : "=m"(atomic->value)
        : "r"(value)
        : "memory"
    );
}


/*
 * ========================================================
 * 32-bit EXCHANGE
 * ========================================================
 */

static inline uint32_t atomic_exchange_u32(
    atomic_u32_t *atomic,
    uint32_t value)
{
    __asm__ __volatile__(
        "xchgl %0, %1"
        : "+r"(value),
          "+m"(atomic->value)
        :
        : "memory"
    );

    return value;
}


/*
 * ========================================================
 * 32-bit COMPARE EXCHANGE
 * ========================================================
 */

static inline uint32_t atomic_compare_exchange_u32(
    atomic_u32_t *atomic,
    uint32_t expected,
    uint32_t desired)
{
    uint32_t previous;

    __asm__ __volatile__(
        "lock cmpxchgl %2, %1"
        : "=a"(previous),
          "+m"(atomic->value)
        : "r"(desired),
          "0"(expected)
        : "memory"
    );

    return previous;
}


/*
 * ========================================================
 * Atomic self-test
 * ========================================================
 */

int atomic_self_test(void);


#endif