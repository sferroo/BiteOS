#include <stdint.h>

#include "acpi.h"
#include "multiboot.h"
#include "serial.h"


/*
 * ============================================================
 * ACPI signatures
 * ============================================================
 */

static const char acpi_rsdp_signature[8] =
{
    'R', 'S', 'D', ' ', 'P', 'T', 'R', ' '
};


static const char acpi_madt_signature[4] =
{
    'A', 'P', 'I', 'C'
};


/*
 * ============================================================
 * ACPI structures
 * ============================================================
 */

typedef struct __attribute__((packed))
{
    char signature[8];

    uint8_t checksum;

    char oem_id[6];

    uint8_t revision;

    uint32_t rsdt_address;

} acpi_rsdp_v1_t;


typedef struct __attribute__((packed))
{
    acpi_rsdp_v1_t first;

    uint32_t length;

    uint64_t xsdt_address;

    uint8_t extended_checksum;

    uint8_t reserved[3];

} acpi_rsdp_v2_t;


typedef struct __attribute__((packed))
{
    char signature[4];

    uint32_t length;

    uint8_t revision;

    uint8_t checksum;

    char oem_id[6];

    char oem_table_id[8];

    uint32_t oem_revision;

    uint32_t creator_id;

    uint32_t creator_revision;

} acpi_sdt_header_t;


typedef struct __attribute__((packed))
{
    acpi_sdt_header_t header;

    uint32_t local_apic_address;

    uint32_t flags;

} acpi_madt_t;


typedef struct __attribute__((packed))
{
    uint8_t type;
    uint8_t length;

} acpi_madt_entry_header_t;


typedef struct __attribute__((packed))
{
    uint8_t type;
    uint8_t length;

    uint8_t processor_uid;

    uint8_t apic_id;

    uint32_t flags;

} acpi_madt_local_apic_t;


/*
 * ============================================================
 * ACPI constants
 * ============================================================
 */

#define ACPI_RSDP_V1_LENGTH       20U
#define ACPI_RSDP_V2_MIN_LENGTH   36U

#define ACPI_MADT_TYPE_LOCAL_APIC 0U

#define ACPI_MADT_FLAG_ENABLED       (1U << 0)
#define ACPI_MADT_FLAG_ONLINE_CAPABLE (1U << 1)


/*
 * ============================================================
 * Global ACPI state
 * ============================================================
 */

static acpi_info_t acpi_info;


/*
 * ============================================================
 * Utility
 * ============================================================
 */

static int acpi_signature_equal(
    const char *a,
    const char *b,
    uint32_t length
)
{
    for (uint32_t i = 0; i < length; i++)
    {
        if (a[i] != b[i])
        {
            return 0;
        }
    }

    return 1;
}


static uint8_t acpi_checksum(
    const uint8_t *data,
    uint32_t length
)
{
    uint8_t sum = 0;

    for (uint32_t i = 0; i < length; i++)
    {
        sum = (uint8_t)(sum + data[i]);
    }

    return sum;
}


/*
 * ============================================================
 * Physical address validation
 * ============================================================
 *
 * The current early kernel identity-maps the first 4 GiB.
 *
 * ACPI tables above 4 GiB are therefore not dereferenced yet.
 *
 * Full physical ACPI mapping belongs to a later memory phase.
 * ============================================================
 */

static int acpi_address_valid(
    uint64_t address
)
{
    if (address == 0)
    {
        return 0;
    }

    if (address > 0xFFFFFFFFULL)
    {
        return 0;
    }

    return 1;
}


/*
 * ============================================================
 * RSDP validation
 * ============================================================
 */

static int acpi_validate_rsdp(
    const uint8_t *rsdp
)
{
    if (rsdp == 0)
    {
        return -1;
    }


    /*
     * --------------------------------------------------------
     * Signature
     * --------------------------------------------------------
     */

    if (!acpi_signature_equal(
            (const char *)rsdp,
            acpi_rsdp_signature,
            8
        ))
    {
        serial_write_string(
            "[ACPI] invalid RSDP signature\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * ACPI 1.0 checksum
     * --------------------------------------------------------
     */

    if (acpi_checksum(
            rsdp,
            ACPI_RSDP_V1_LENGTH
        ) != 0)
    {
        serial_write_string(
            "[ACPI] RSDP checksum FAILED\n"
        );

        return -1;
    }


    const acpi_rsdp_v1_t *rsdp_v1 =
        (const acpi_rsdp_v1_t *)rsdp;


    /*
     * --------------------------------------------------------
     * ACPI 1.0
     * --------------------------------------------------------
     */

    if (rsdp_v1->revision < 2)
    {
        serial_write_string(
            "[ACPI] RSDP revision 1.x\n"
        );

        return 0;
    }


    /*
     * --------------------------------------------------------
     * ACPI 2.0+
     * --------------------------------------------------------
     */

    const acpi_rsdp_v2_t *rsdp_v2 =
        (const acpi_rsdp_v2_t *)rsdp;


    if (rsdp_v2->length < ACPI_RSDP_V2_MIN_LENGTH)
    {
        serial_write_string(
            "[ACPI] invalid RSDP length\n"
        );

        return -1;
    }


    if (acpi_checksum(
            rsdp,
            rsdp_v2->length
        ) != 0)
    {
        serial_write_string(
            "[ACPI] extended RSDP checksum FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "[ACPI] RSDP checksum OK\n"
    );


    return 0;
}


/*
 * ============================================================
 * SDT validation
 * ============================================================
 */

static int acpi_validate_sdt(
    const acpi_sdt_header_t *header
)
{
    if (header == 0)
    {
        return -1;
    }


    if (header->length < sizeof(acpi_sdt_header_t))
    {
        return -1;
    }


    if (acpi_checksum(
            (const uint8_t *)header,
            header->length
        ) != 0)
    {
        return -1;
    }


    return 0;
}


/*
 * ============================================================
 * MADT CPU registration
 * ============================================================
 */

static void acpi_register_cpu(
    uint32_t apic_id,
    uint32_t flags
)
{
    if (acpi_info.cpu_count >= ACPI_MAX_CPUS)
    {
        serial_write_string(
            "[ACPI] CPU table full\n"
        );

        return;
    }


    acpi_cpu_info_t *cpu =
        &acpi_info.cpus[acpi_info.cpu_count];


    cpu->apic_id =
        apic_id;

    cpu->enabled =
        (flags & ACPI_MADT_FLAG_ENABLED) != 0;

    cpu->online_capable =
        (flags & ACPI_MADT_FLAG_ONLINE_CAPABLE) != 0;


    /*
     * Only usable or online-capable processors belong
     * to the discovered CPU table.
     */

    if (!cpu->enabled &&
        !cpu->online_capable)
    {
        return;
    }


    acpi_info.cpu_count++;
}


/*
 * ============================================================
 * MADT parser
 * ============================================================
 */

static int acpi_parse_madt(
    const acpi_madt_t *madt
)
{
    if (madt == 0)
    {
        return -1;
    }


    if (acpi_validate_sdt(
            &madt->header
        ) != 0)
    {
        serial_write_string(
            "[ACPI] MADT checksum FAILED\n"
        );

        return -1;
    }


    acpi_info.madt_found = 1;


    serial_write_string(
        "[ACPI] MADT found\n"
    );


    uint32_t entries_length =
        madt->header.length -
        (uint32_t)sizeof(acpi_madt_t);


    const uint8_t *entry_ptr =
        ((const uint8_t *)madt) +
        sizeof(acpi_madt_t);


    uint32_t offset = 0;


    while (offset < entries_length)
    {
        if (entries_length - offset <
            sizeof(acpi_madt_entry_header_t))
        {
            return -1;
        }


        const acpi_madt_entry_header_t *entry =
            (const acpi_madt_entry_header_t *)
                (entry_ptr + offset);


        if (entry->length < 2)
        {
            return -1;
        }


        if (entry->length >
            entries_length - offset)
        {
            return -1;
        }


        /*
         * ----------------------------------------------------
         * Processor Local APIC
         * ----------------------------------------------------
         */

        if (entry->type ==
            ACPI_MADT_TYPE_LOCAL_APIC)
        {
            if (entry->length >=
                sizeof(acpi_madt_local_apic_t))
            {
                const acpi_madt_local_apic_t *local_apic =
                    (const acpi_madt_local_apic_t *)entry;


                acpi_register_cpu(
                    local_apic->apic_id,
                    local_apic->flags
                );
            }
        }


        offset += entry->length;
    }


    return 0;
}


/*
 * ============================================================
 * Search RSDT for MADT
 * ============================================================
 */

static int acpi_parse_rsdt(
    uint32_t rsdt_address
)
{
    if (!acpi_address_valid(
            rsdt_address
        ))
    {
        return -1;
    }


    const acpi_sdt_header_t *rsdt =
        (const acpi_sdt_header_t *)
            (uintptr_t)rsdt_address;


    if (!acpi_signature_equal(
            rsdt->signature,
            "RSDT",
            4
        ))
    {
        return -1;
    }


    if (acpi_validate_sdt(
            rsdt
        ) != 0)
    {
        serial_write_string(
            "[ACPI] RSDT checksum FAILED\n"
        );

        return -1;
    }


    uint32_t entries_bytes =
        rsdt->length -
        (uint32_t)sizeof(acpi_sdt_header_t);


    uint32_t entry_count =
        entries_bytes / sizeof(uint32_t);


    const uint32_t *entries =
        (const uint32_t *)(
            (uintptr_t)rsdt +
            sizeof(acpi_sdt_header_t)
        );


    for (uint32_t i = 0;
         i < entry_count;
         i++)
    {
        uint32_t address =
            entries[i];


        if (!acpi_address_valid(
                address
            ))
        {
            continue;
        }


        const acpi_sdt_header_t *table =
            (const acpi_sdt_header_t *)
                (uintptr_t)address;


        if (acpi_signature_equal(
                table->signature,
                acpi_madt_signature,
                4
            ))
        {
            return acpi_parse_madt(
                (const acpi_madt_t *)table
            );
        }
    }


    return -1;
}


/*
 * ============================================================
 * Search XSDT for MADT
 * ============================================================
 */

static int acpi_parse_xsdt(
    uint64_t xsdt_address
)
{
    if (!acpi_address_valid(
            xsdt_address
        ))
    {
        return -1;
    }


    const acpi_sdt_header_t *xsdt =
        (const acpi_sdt_header_t *)
            (uintptr_t)xsdt_address;


    if (!acpi_signature_equal(
            xsdt->signature,
            "XSDT",
            4
        ))
    {
        return -1;
    }


    if (acpi_validate_sdt(
            xsdt
        ) != 0)
    {
        serial_write_string(
            "[ACPI] XSDT checksum FAILED\n"
        );

        return -1;
    }


    uint32_t entries_bytes =
        xsdt->length -
        (uint32_t)sizeof(acpi_sdt_header_t);


    uint32_t entry_count =
        entries_bytes / sizeof(uint64_t);


    const uint64_t *entries =
        (const uint64_t *)(
            (uintptr_t)xsdt +
            sizeof(acpi_sdt_header_t)
        );


    for (uint32_t i = 0;
         i < entry_count;
         i++)
    {
        uint64_t address =
            entries[i];


        if (!acpi_address_valid(
                address
            ))
        {
            continue;
        }


        const acpi_sdt_header_t *table =
            (const acpi_sdt_header_t *)
                (uintptr_t)address;


        if (acpi_signature_equal(
                table->signature,
                acpi_madt_signature,
                4
            ))
        {
            return acpi_parse_madt(
                (const acpi_madt_t *)table
            );
        }
    }


    return -1;
}


/*
 * ============================================================
 * Multiboot2 ACPI discovery
 * ============================================================
 */

static const uint8_t *acpi_find_rsdp(
    uint64_t multiboot_info
)
{
    if (multiboot_info == 0)
    {
        return 0;
    }


    const multiboot_info_t *info =
        (const multiboot_info_t *)
            (uintptr_t)multiboot_info;


    if (info->total_size < 16)
    {
        return 0;
    }


    const uint8_t *base =
        (const uint8_t *)info;


    uint32_t total_size =
        info->total_size;


    uint32_t offset = 8;


    while (offset + sizeof(multiboot_tag_t)
           <= total_size)
    {
        const multiboot_tag_t *tag =
            (const multiboot_tag_t *)
                (base + offset);


        if (tag->size < 8)
        {
            return 0;
        }


        if (offset + tag->size >
            total_size)
        {
            return 0;
        }


        if (tag->type ==
                MULTIBOOT_TAG_TYPE_ACPI_OLD ||
            tag->type ==
                MULTIBOOT_TAG_TYPE_ACPI_NEW)
        {
            if (tag->size < 8 + ACPI_RSDP_V1_LENGTH)
            {
                return 0;
            }


            serial_write_string(
                "[ACPI] RSDP tag found\n"
            );


            return base + offset + 8;
        }


        if (tag->type ==
            MULTIBOOT_TAG_TYPE_END)
        {
            break;
        }


        uint32_t next_offset =
            (tag->size + 7U) &
            ~7U;


        if (next_offset == 0)
        {
            return 0;
        }


        offset += next_offset;
    }


    return 0;
}


/*
 * ============================================================
 * ACPI initialization
 * ============================================================
 */

int acpi_init(
    uint64_t multiboot_info
)
{
    /*
     * Clear global state.
     */

    acpi_info.cpu_count = 0;
    acpi_info.madt_found = 0;
    acpi_info.valid = 0;


    for (uint32_t i = 0;
         i < ACPI_MAX_CPUS;
         i++)
    {
        acpi_info.cpus[i].apic_id = 0;
        acpi_info.cpus[i].enabled = 0;
        acpi_info.cpus[i].online_capable = 0;
    }


    serial_write_string(
        "[ACPI] scanning Multiboot2 tags\n"
    );


    /*
     * --------------------------------------------------------
     * Locate RSDP
     * --------------------------------------------------------
     */

    const uint8_t *rsdp =
        acpi_find_rsdp(
            multiboot_info
        );


    if (rsdp == 0)
    {
        serial_write_string(
            "[ACPI] RSDP not found\n"
        );

        return -1;
    }


    /*
     * --------------------------------------------------------
     * Validate RSDP
     * --------------------------------------------------------
     */

    if (acpi_validate_rsdp(
            rsdp
        ) != 0)
    {
        return -1;
    }


    const acpi_rsdp_v1_t *rsdp_v1 =
        (const acpi_rsdp_v1_t *)rsdp;


    /*
     * --------------------------------------------------------
     * Prefer XSDT on ACPI 2.0+
     * --------------------------------------------------------
     */

    if (rsdp_v1->revision >= 2)
    {
        const acpi_rsdp_v2_t *rsdp_v2 =
            (const acpi_rsdp_v2_t *)rsdp;


        if (rsdp_v2->xsdt_address != 0)
        {
            serial_write_string(
                "[ACPI] searching XSDT\n"
            );


            if (acpi_parse_xsdt(
                    rsdp_v2->xsdt_address
                ) == 0)
            {
                if (acpi_info.cpu_count == 0)
                {
                    serial_write_string(
                        "[ACPI] MADT contains no CPUs\n"
                    );

                    return -1;
                }


                acpi_info.valid = 1;

                return 0;
            }
        }
    }


    /*
     * --------------------------------------------------------
     * Fallback to RSDT
     * --------------------------------------------------------
     */

    if (rsdp_v1->rsdt_address != 0)
    {
        serial_write_string(
            "[ACPI] searching RSDT\n"
        );


        if (acpi_parse_rsdt(
                rsdp_v1->rsdt_address
            ) == 0)
        {
            if (acpi_info.cpu_count == 0)
            {
                serial_write_string(
                    "[ACPI] MADT contains no CPUs\n"
                );

                return -1;
            }


            acpi_info.valid = 1;

            return 0;
        }
    }


    serial_write_string(
        "[ACPI] MADT not found\n"
    );


    return -1;
}


/*
 * ============================================================
 * ACPI information
 * ============================================================
 */

const acpi_info_t *acpi_get_info(void)
{
    return &acpi_info;
}


/*
 * ============================================================
 * ACPI self-test
 * ============================================================
 */

int acpi_self_test(void)
{
    serial_write_string(
        "[ACPI] self-test start\n"
    );


    if (!acpi_info.valid)
    {
        serial_write_string(
            "[ACPI] self-test FAILED: invalid state\n"
        );

        return -1;
    }


    if (!acpi_info.madt_found)
    {
        serial_write_string(
            "[ACPI] self-test FAILED: MADT missing\n"
        );

        return -1;
    }


    if (acpi_info.cpu_count == 0)
    {
        serial_write_string(
            "[ACPI] self-test FAILED: no CPUs\n"
        );

        return -1;
    }


    serial_write_string(
        "[ACPI] self-test PASS\n"
    );


    return 0;
}