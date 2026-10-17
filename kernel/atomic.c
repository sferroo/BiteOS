#include <stdint.h>

#include "atomic.h"
#include "serial.h"


/*
 * ========================================================
 * Atomic Self-Test
 * ========================================================
 *
 * This test executes before atomic primitives are used by
 * the SMP synchronization layer.
 *
 * It verifies:
 *
 *  - 64-bit load
 *  - 64-bit store
 *  - 64-bit exchange
 *  - 64-bit compare-exchange success
 *  - 64-bit compare-exchange failure
 *  - 64-bit fetch-add
 *  - 64-bit fetch-sub
 *  - 32-bit load
 *  - 32-bit store
 *  - 32-bit exchange
 *  - 32-bit compare-exchange
 *  - memory barriers
 */


/*
 * ========================================================
 * Failure helper
 * ========================================================
 */

static int atomic_test_fail(const char *message)
{
    serial_write_string(message);
    return -1;
}


/*
 * ========================================================
 * Self-test
 * ========================================================
 */

int atomic_self_test(void)
{
    serial_write_string(
        "[ATOMIC] self-test start\n"
    );


    /*
     * ====================================================
     * 64-bit LOAD / STORE
     * ====================================================
     */

    atomic_u64_t value64 = {
        .value = 0
    };


    atomic_store_u64(
        &value64,
        42
    );


    if (atomic_load_u64(&value64) != 42)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 load/store FAILED\n"
        );
    }


    /*
     * ====================================================
     * 64-bit EXCHANGE
     * ====================================================
     */

    uint64_t old64 =
        atomic_exchange_u64(
            &value64,
            100
        );


    if (old64 != 42)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 exchange old FAILED\n"
        );
    }


    if (atomic_load_u64(&value64) != 100)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 exchange new FAILED\n"
        );
    }


    /*
     * ====================================================
     * 64-bit COMPARE EXCHANGE
     *
     * Expected value matches.
     *
     * 100 -> 200
     * ====================================================
     */

    old64 =
        atomic_compare_exchange_u64(
            &value64,
            100,
            200
        );


    if (old64 != 100)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 cmpxchg success old FAILED\n"
        );
    }


    if (atomic_load_u64(&value64) != 200)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 cmpxchg success new FAILED\n"
        );
    }


    /*
     * ====================================================
     * 64-bit COMPARE EXCHANGE FAILURE
     *
     * Current value = 200
     *
     * Expected = 100
     *
     * Therefore:
     *
     *     value must remain 200
     * ====================================================
     */

    old64 =
        atomic_compare_exchange_u64(
            &value64,
            100,
            300
        );


    if (old64 != 200)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 cmpxchg failure old FAILED\n"
        );
    }


    if (atomic_load_u64(&value64) != 200)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 cmpxchg failure modified value\n"
        );
    }


    /*
     * ====================================================
     * 64-bit FETCH ADD
     *
     * 200 -> 205
     * ====================================================
     */

    old64 =
        atomic_fetch_add_u64(
            &value64,
            5
        );


    if (old64 != 200)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_add old FAILED\n"
        );
    }


    if (atomic_load_u64(&value64) != 205)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_add new FAILED\n"
        );
    }


    /*
     * ====================================================
     * 64-bit FETCH SUB
     *
     * 205 -> 200
     * ====================================================
     */

    old64 =
        atomic_fetch_sub_u64(
            &value64,
            5
        );


    if (old64 != 205)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_sub old FAILED\n"
        );
    }


    if (atomic_load_u64(&value64) != 200)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_sub new FAILED\n"
        );
    }


    /*
     * ====================================================
     * 64-bit FETCH AND
     *
     * 0xF0F0F0F0 & 0x00FF00FF -> 0x00F000F0
     * ====================================================
     */

    atomic_store_u64(
        &value64,
        0xF0F0F0F0ULL
    );

    old64 =
        atomic_fetch_and_u64(
            &value64,
            0x00FF00FFULL
        );

    if (old64 != 0xF0F0F0F0ULL)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_and old FAILED\n"
        );
    }

    if (atomic_load_u64(&value64) != 0x00F000F0ULL)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_and new FAILED\n"
        );
    }

    /* Test single-bit clearing */
    old64 =
        atomic_fetch_and_u64(
            &value64,
            ~(1ULL << 4)
        );

    if ((old64 & (1ULL << 4)) == 0ULL)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_and bit4 was not set FAILED\n"
        );
    }

    if ((atomic_load_u64(&value64) & (1ULL << 4)) != 0ULL)
    {
        return atomic_test_fail(
            "[ATOMIC] u64 fetch_and bit4 not cleared FAILED\n"
        );
    }


    /*
     * ====================================================
     * 32-bit LOAD / STORE
     * ====================================================
     */

    atomic_u32_t value32 = {
        .value = 0
    };


    atomic_store_u32(
        &value32,
        10
    );


    if (atomic_load_u32(&value32) != 10)
    {
        return atomic_test_fail(
            "[ATOMIC] u32 load/store FAILED\n"
        );
    }


    /*
     * ====================================================
     * 32-bit EXCHANGE
     *
     * 10 -> 20
     * ====================================================
     */

    uint32_t old32 =
        atomic_exchange_u32(
            &value32,
            20
        );


    if (old32 != 10)
    {
        return atomic_test_fail(
            "[ATOMIC] u32 exchange old FAILED\n"
        );
    }


    if (atomic_load_u32(&value32) != 20)
    {
        return atomic_test_fail(
            "[ATOMIC] u32 exchange new FAILED\n"
        );
    }


    /*
     * ====================================================
     * 32-bit COMPARE EXCHANGE
     *
     * 20 -> 30
     * ====================================================
     */

    old32 =
        atomic_compare_exchange_u32(
            &value32,
            20,
            30
        );


    if (old32 != 20)
    {
        return atomic_test_fail(
            "[ATOMIC] u32 cmpxchg old FAILED\n"
        );
    }


    if (atomic_load_u32(&value32) != 30)
    {
        return atomic_test_fail(
            "[ATOMIC] u32 cmpxchg new FAILED\n"
        );
    }


    /*
     * ====================================================
     * 32-bit COMPARE EXCHANGE FAILURE
     *
     * Current = 30
     *
     * Expected = 20
     *
     * Value must remain 30.
     * ====================================================
     */

    old32 =
        atomic_compare_exchange_u32(
            &value32,
            20,
            40
        );


    if (old32 != 30)
    {
        return atomic_test_fail(
            "[ATOMIC] u32 cmpxchg failure old FAILED\n"
        );
    }


    if (atomic_load_u32(&value32) != 30)
    {
        return atomic_test_fail(
            "[ATOMIC] u32 cmpxchg failure modified value\n"
        );
    }


    /*
     * ====================================================
     * MEMORY BARRIERS
     * ====================================================
     */

    atomic_compiler_barrier();

    atomic_rmb();

    atomic_wmb();

    atomic_mb();


    /*
     * ====================================================
     * FINAL RESULT
     * ====================================================
     */

    serial_write_string(
        "[ATOMIC] self-test PASS\n"
    );


    return 0;
}