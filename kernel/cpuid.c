#include <stdint.h>

#include "cpuid.h"
#include "serial.h"


/*
 * ============================================================
 * Global discovery state
 * ============================================================
 */

static cpuid_info_t cpuid_info;


/*
 * ============================================================
 * CPUID instruction
 * ============================================================
 */

void cpuid(
    uint32_t leaf,
    uint32_t *eax,
    uint32_t *ebx,
    uint32_t *ecx,
    uint32_t *edx
)
{
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;

    __asm__ __volatile__(
        "cpuid"
        : "=a"(a),
          "=b"(b),
          "=c"(c),
          "=d"(d)
        : "a"(leaf)
        : "memory"
    );

    *eax = a;
    *ebx = b;
    *ecx = c;
    *edx = d;
}


/*
 * CPUID with subleaf.
 */
void cpuid_count(
    uint32_t leaf,
    uint32_t subleaf,
    uint32_t *eax,
    uint32_t *ebx,
    uint32_t *ecx,
    uint32_t *edx
)
{
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;

    __asm__ __volatile__(
        "cpuid"
        : "=a"(a),
          "=b"(b),
          "=c"(c),
          "=d"(d)
        : "a"(leaf),
          "c"(subleaf)
        : "memory"
    );

    *eax = a;
    *ebx = b;
    *ecx = c;
    *edx = d;
}


/*
 * ============================================================
 * CPUID availability
 * ============================================================
 *
 * On x86-64 CPUID is architecturally available. We still keep
 * the check explicit so the CPU layer has a well-defined
 * capability test.
 */

static int cpuid_available(void)
{
    uint64_t original;
    uint64_t modified;

    __asm__ __volatile__(
        "pushfq\n"
        "popq %0"
        : "=r"(original)
        :
        : "memory"
    );

    modified = original ^ (1ULL << 21);

    __asm__ __volatile__(
        "pushq %0\n"
        "popfq"
        :
        : "r"(modified)
        : "memory"
    );

    __asm__ __volatile__(
        "pushfq\n"
        "popq %0"
        : "=r"(modified)
        :
        : "memory"
    );

    /*
     * Restore the original flags exactly.
     */
    __asm__ __volatile__(
        "pushq %0\n"
        "popfq"
        :
        : "r"(original)
        : "memory"
    );

    return ((modified ^ original) & (1ULL << 21)) != 0ULL;
}


/*
 * ============================================================
 * Initialization
 * ============================================================
 */

int cpuid_init(void)
{
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;


    /*
     * Clear discovery state.
     */
    for (uint64_t i = 0;
         i < sizeof(cpuid_info);
         ++i)
    {
        ((uint8_t *)&cpuid_info)[i] = 0;
    }


    if (!cpuid_available())
    {
        serial_write_string(
            "[CPU] CPUID unavailable\n"
        );

        return -1;
    }


    /*
     * Basic maximum leaf.
     */
    cpuid(
        0,
        &eax,
        &ebx,
        &ecx,
        &edx
    );

    cpuid_info.max_basic_leaf = eax;


    /*
     * Vendor string.
     *
     * EBX, EDX, ECX order is the architectural CPUID order.
     */
    cpuid_info.vendor[0] =
        (char)(ebx >> 0);
    cpuid_info.vendor[1] =
        (char)(ebx >> 8);
    cpuid_info.vendor[2] =
        (char)(ebx >> 16);
    cpuid_info.vendor[3] =
        (char)(ebx >> 24);

    cpuid_info.vendor[4] =
        (char)(edx >> 0);
    cpuid_info.vendor[5] =
        (char)(edx >> 8);
    cpuid_info.vendor[6] =
        (char)(edx >> 16);
    cpuid_info.vendor[7] =
        (char)(edx >> 24);

    cpuid_info.vendor[8] =
        (char)(ecx >> 0);
    cpuid_info.vendor[9] =
        (char)(ecx >> 8);
    cpuid_info.vendor[10] =
        (char)(ecx >> 16);
    cpuid_info.vendor[11] =
        (char)(ecx >> 24);

    cpuid_info.vendor[12] = '\0';


    /*
     * Extended maximum leaf.
     */
    cpuid(
        0x80000000U,
        &eax,
        &ebx,
        &ecx,
        &edx
    );

    cpuid_info.max_extended_leaf = eax;


    /*
     * Leaf 1:
     *
     * EBX[31:24] = initial local APIC ID
     * EBX[23:16] = logical processors/package
     */
    if (cpuid_info.max_basic_leaf >= 1U)
    {
        cpuid(
            1,
            &eax,
            &ebx,
            &ecx,
            &edx
        );

        cpuid_info.initial_apic_id =
            (ebx >> 24) & 0xFFU;

        cpuid_info.logical_cpus =
            (ebx >> 16) & 0xFFU;
    }


    /*
     * Prefer modern topology enumeration:
     *
     * 0x1F when available, otherwise 0x0B.
     */
    if (cpuid_info.max_basic_leaf >= 0x1FU)
    {
        cpuid_info.topology_leaf = 0x1FU;
    }
    else if (cpuid_info.max_basic_leaf >= 0x0BU)
    {
        cpuid_info.topology_leaf = 0x0BU;
    }
    else
    {
        cpuid_info.topology_leaf = 0U;
    }


    /*
     * Walk topology levels and use the final non-zero logical
     * processor count exposed by the topology leaves.
     *
     * This is intentionally bounded to 32 subleaves.
     */
    if (cpuid_info.topology_leaf != 0U)
    {
        uint32_t topology_count = 0U;

        for (uint32_t subleaf = 0U;
             subleaf < 32U;
             ++subleaf)
        {
            cpuid_count(
                cpuid_info.topology_leaf,
                subleaf,
                &eax,
                &ebx,
                &ecx,
                &edx
            );

            /*
             * EBX == 0 terminates the topology enumeration.
             */
            if (ebx == 0U)
            {
                break;
            }

            uint32_t level_count =
                eax & 0x1FU;

            /*
             * For each valid level, EBX is the number of
             * logical processors at that level.
             */
            if (level_count != 0U)
            {
                topology_count = ebx;
            }

            /*
             * Level type 0 means invalid/termination.
             */
            uint32_t level_type =
                (ecx >> 8) & 0xFFU;

            if (level_type == 0U)
            {
                break;
            }
        }

        if (topology_count != 0U)
        {
            cpuid_info.logical_cpus =
                topology_count;
        }

        cpuid_info.topology_valid =
            topology_count != 0U ? 1U : 0U;
    }


    /*
     * A conforming CPU must report at least one logical CPU.
     */
    if (cpuid_info.logical_cpus == 0U)
    {
        cpuid_info.logical_cpus = 1U;
    }


    serial_write_string(
        "[CPU] CPUID topology initialized\n"
    );

    return 0;
}


/*
 * ============================================================
 * Information accessor
 * ============================================================
 */

const cpuid_info_t *cpuid_get_info(void)
{
    return &cpuid_info;
}


/*
 * ============================================================
 * Self-test
 * ============================================================
 */

int cpuid_self_test(void)
{
    serial_write_string(
        "[CPU] CPUID self-test start\n"
    );


    if (!cpuid_available())
    {
        serial_write_string(
            "[CPU] CPUID self-test FAILED: unavailable\n"
        );

        return -1;
    }


    if (cpuid_info.max_basic_leaf < 1U)
    {
        serial_write_string(
            "[CPU] CPUID self-test FAILED: leaf 1 unavailable\n"
        );

        return -1;
    }


    if (cpuid_info.vendor[0] == '\0')
    {
        serial_write_string(
            "[CPU] CPUID self-test FAILED: vendor missing\n"
        );

        return -1;
    }


    if (cpuid_info.logical_cpus == 0U)
    {
        serial_write_string(
            "[CPU] CPUID self-test FAILED: CPU count zero\n"
        );

        return -1;
    }


    serial_write_string(
        "[CPU] CPUID self-test PASS\n"
    );

    return 0;
}