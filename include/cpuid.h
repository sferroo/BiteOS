#ifndef CPUID_H
#define CPUID_H

#include <stdint.h>


/*
 * ============================================================
 * BiteOS CPU Identification / Topology
 * ============================================================
 *
 * The CPUID layer is deliberately independent from the
 * scheduler. It discovers hardware CPU information without
 * enabling SMP yet.
 */

#define CPUID_VENDOR_LENGTH 13


typedef struct
{
    uint32_t max_basic_leaf;
    uint32_t max_extended_leaf;

    char vendor[CPUID_VENDOR_LENGTH];

    uint32_t initial_apic_id;
    uint32_t logical_cpus;

    uint32_t topology_leaf;
    uint8_t topology_valid;
} cpuid_info_t;


/*
 * Initialize and discover the BSP CPU topology.
 */
int cpuid_init(void);


/*
 * Read-only access to the discovered information.
 */
const cpuid_info_t *cpuid_get_info(void);


/*
 * Verify that CPUID is available and the basic discovery path
 * works correctly.
 */
int cpuid_self_test(void);


/*
 * Direct CPUID helpers.
 */
void cpuid(
    uint32_t leaf,
    uint32_t *eax,
    uint32_t *ebx,
    uint32_t *ecx,
    uint32_t *edx
);

void cpuid_count(
    uint32_t leaf,
    uint32_t subleaf,
    uint32_t *eax,
    uint32_t *ebx,
    uint32_t *ecx,
    uint32_t *edx
);

#endif
