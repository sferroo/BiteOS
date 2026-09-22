#ifndef ACPI_H
#define ACPI_H

#include <stdint.h>

#define ACPI_MAX_CPUS 64U

typedef struct
{
    uint32_t apic_id;
    uint8_t enabled;
    uint8_t online_capable;
} acpi_cpu_info_t;

typedef struct
{
    uint32_t cpu_count;
    uint8_t madt_found;
    uint8_t valid;

    acpi_cpu_info_t cpus[ACPI_MAX_CPUS];
} acpi_info_t;

int acpi_init(uint64_t multiboot_info);

const acpi_info_t *acpi_get_info(void);

int acpi_self_test(void);

#endif