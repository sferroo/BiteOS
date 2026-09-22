#include "panic.h"

#include <stdint.h>

#include "serial.h"
#include "vga.h"


/*
 * ============================================================
 * VGA
 * ============================================================
 */

#define VGA_WIDTH  80
#define VGA_HEIGHT 25

#define VGA_MEMORY ((volatile uint16_t *)0xB8000)

#define PANIC_COLOR 0x4F


/*
 * ============================================================
 * Local helpers
 * ============================================================
 */

static void panic_vga_write_at(
    int row,
    int column,
    const char *text
)
{
    if (text == 0)
        return;

    if (row < 0 || row >= VGA_HEIGHT)
        return;

    if (column < 0 || column >= VGA_WIDTH)
        return;

    volatile uint16_t *video =
        VGA_MEMORY;

    int position =
        row * VGA_WIDTH + column;

    for (int i = 0;
         text[i] != '\0' &&
         column + i < VGA_WIDTH;
         i++)
    {
        video[position + i] =
            ((uint16_t)PANIC_COLOR << 8) |
            (uint8_t)text[i];
    }
}


static void panic_vga_clear(void)
{
    volatile uint16_t *video =
        VGA_MEMORY;

    for (int i = 0;
         i < VGA_WIDTH * VGA_HEIGHT;
         i++)
    {
        video[i] =
            ((uint16_t)PANIC_COLOR << 8) |
            (uint8_t)' ';
    }
}


static void panic_serial_write_hex64(
    uint64_t value
)
{
    static const char digits[] =
        "0123456789ABCDEF";

    serial_write_string("0x");

    for (int shift = 60;
         shift >= 0;
         shift -= 4)
    {
        serial_write_char(
            digits[
                (value >> shift) & 0xFULL
            ]
        );
    }
}


static void panic_vga_hex64(
    int row,
    int column,
    uint64_t value
)
{
    static const char digits[] =
        "0123456789ABCDEF";

    volatile uint16_t *video =
        VGA_MEMORY;

    int position =
        row * VGA_WIDTH + column;

    /*
     * 18 caratteri:
     *
     * 0x + 16 hexadecimal digits.
     */
    for (int i = 0; i < 18; i++)
    {
        char c;

        if (i == 0)
        {
            c = '0';
        }
        else if (i == 1)
        {
            c = 'x';
        }
        else
        {
            int shift =
                60 - ((i - 2) * 4);

            c =
                digits[
                    (value >> shift) & 0xFULL
                ];
        }

        if (column + i >= VGA_WIDTH)
            break;

        video[position + i] =
            ((uint16_t)PANIC_COLOR << 8) |
            (uint8_t)c;
    }
}


/*
 * ============================================================
 * Panic header
 * ============================================================
 */

static void panic_vga_header(
    const char *reason
)
{
    panic_vga_clear();

    panic_vga_write_at(
        0,
        0,
        "==================== !!! KERNEL PANIC !!! ===================="
    );

    panic_vga_write_at(
        2,
        2,
        "Reason:"
    );

    panic_vga_write_at(
        2,
        12,
        reason
    );

    panic_vga_write_at(
        4,
        2,
        "CPU CONTEXT"
    );

    panic_vga_write_at(
        5,
        2,
        "Vector:"
    );

    panic_vga_write_at(
        6,
        2,
        "Error:"
    );

    panic_vga_write_at(
        7,
        2,
        "RIP:"
    );

    panic_vga_write_at(
        8,
        2,
        "CS:"
    );

    panic_vga_write_at(
        9,
        2,
        "RFLAGS:"
    );

    panic_vga_write_at(
        10,
        2,
        "RSP:"
    );

    panic_vga_write_at(
        12,
        2,
        "SYSTEM HALTED"
    );

    panic_vga_write_at(
        14,
        0,
        "=============================================================="
    );
}


/*
 * ============================================================
 * Context output
 * ============================================================
 */

static void panic_print_context(
    const cpu_context_t *frame
)
{
    if (frame == 0)
        return;

    /*
     * VGA
     */

    panic_vga_hex64(
        5,
        14,
        frame->vector
    );

    panic_vga_hex64(
        6,
        14,
        frame->error_code
    );

    panic_vga_hex64(
        7,
        14,
        frame->rip
    );

    panic_vga_hex64(
        8,
        14,
        frame->cs
    );

    panic_vga_hex64(
        9,
        14,
        frame->rflags
    );

    /*
     * RSP is not part of cpu_context_t because the
     * saved stack pointer is represented by the frame
     * address itself.
     *
     * The frame address is therefore the beginning of
     * the saved register frame.
     */
    panic_vga_hex64(
        10,
        14,
        (uint64_t)(uintptr_t)frame
    );


    /*
     * Serial
     */

    serial_write_string(
        "[PANIC] CPU context\n"
    );

    serial_write_string(
        "  vector  = "
    );

    panic_serial_write_hex64(
        frame->vector
    );

    serial_write_string(
        "\n  error   = "
    );

    panic_serial_write_hex64(
        frame->error_code
    );

    serial_write_string(
        "\n  rip     = "
    );

    panic_serial_write_hex64(
        frame->rip
    );

    serial_write_string(
        "\n  cs      = "
    );

    panic_serial_write_hex64(
        frame->cs
    );

    serial_write_string(
        "\n  rflags  = "
    );

    panic_serial_write_hex64(
        frame->rflags
    );

    serial_write_string(
        "\n  frame   = "
    );

    panic_serial_write_hex64(
        (uint64_t)(uintptr_t)frame
    );

    serial_write_string(
        "\n"
    );
}


/*
 * ============================================================
 * Generic panic
 * ============================================================
 */

void panic(
    const char *message
)
{
    __asm__ __volatile__(
        "cli"
        :
        :
        : "memory"
    );

    if (message == 0)
        message = "Unknown kernel panic";

    panic_vga_header(
        message
    );

    serial_write_string(
        "\n"
        "============================================================\n"
        "[BITEOS] !!! KERNEL PANIC !!!\n"
        "Reason: "
    );

    serial_write_string(
        message
    );

    serial_write_string(
        "\n============================================================\n"
    );

    panic_vga_write_at(
        16,
        2,
        "Interrupts disabled."
    );

    panic_vga_write_at(
        17,
        2,
        "Kernel execution stopped."
    );

    panic_vga_write_at(
        19,
        2,
        "SYSTEM HALTED"
    );

    for (;;)
    {
        __asm__ __volatile__(
            "hlt"
        );
    }
}


/*
 * ============================================================
 * Context panic
 * ============================================================
 */

void panic_context(
    const char *message,
    const cpu_context_t *frame
)
{
    __asm__ __volatile__(
        "cli"
        :
        :
        : "memory"
    );

    if (message == 0)
        message = "Unknown exception";

    panic_vga_header(
        message
    );

    panic_print_context(
        frame
    );

    panic_vga_write_at(
        16,
        2,
        "Interrupts disabled."
    );

    panic_vga_write_at(
        17,
        2,
        "Kernel execution stopped."
    );

    serial_write_string(
        "[PANIC] Interrupts disabled\n"
        "[PANIC] Kernel execution stopped\n"
    );

    for (;;)
    {
        __asm__ __volatile__(
            "hlt"
        );
    }
}


/*
 * ============================================================
 * Page Fault panic
 * ============================================================
 */

void panic_page_fault(
    const cpu_context_t *frame,
    uint64_t fault_address
)
{
    __asm__ __volatile__(
        "cli"
        :
        :
        : "memory"
    );

    panic_vga_header(
        "PAGE FAULT"
    );

    /*
     * VGA-specific Page Fault information.
     */

    panic_vga_write_at(
        4,
        2,
        "FAULT ADDRESS:"
    );

    panic_vga_hex64(
        4,
        18,
        fault_address
    );

    panic_vga_write_at(
        5,
        2,
        "Vector:"
    );

    panic_vga_write_at(
        6,
        2,
        "Error:"
    );

    panic_vga_write_at(
        7,
        2,
        "RIP:"
    );

    panic_vga_write_at(
        8,
        2,
        "CS:"
    );

    panic_vga_write_at(
        9,
        2,
        "RFLAGS:"
    );

    panic_vga_write_at(
        10,
        2,
        "Frame:"
    );

    if (frame != 0)
    {
        panic_vga_hex64(
            5,
            14,
            frame->vector
        );

        panic_vga_hex64(
            6,
            14,
            frame->error_code
        );

        panic_vga_hex64(
            7,
            14,
            frame->rip
        );

        panic_vga_hex64(
            8,
            14,
            frame->cs
        );

        panic_vga_hex64(
            9,
            14,
            frame->rflags
        );

        panic_vga_hex64(
            10,
            14,
            (uint64_t)(uintptr_t)frame
        );
    }

    /*
     * Error-code interpretation.
     */

    panic_vga_write_at(
        12,
        2,
        "ACCESS:"
    );

    panic_vga_write_at(
        13,
        2,
        (frame != 0 &&
         (frame->error_code & 0x2ULL))
            ? "WRITE"
            : "READ"
    );

    panic_vga_write_at(
        15,
        2,
        "MODE:"
    );

    panic_vga_write_at(
        15,
        9,
        (frame != 0 &&
         (frame->error_code & 0x4ULL))
            ? "USER"
            : "KERNEL"
    );

    /*
     * Serial output.
     */

    serial_write_string(
        "\n"
        "============================================================\n"
        "[BITEOS] !!! PAGE FAULT !!!\n"
        "============================================================\n"
        "fault_address = "
    );

    serial_write_hex64(
        fault_address
    );

    serial_write_string(
        "\n"
    );

    if (frame != 0)
    {
        serial_write_string(
            "vector        = "
        );

        serial_write_hex64(
            frame->vector
        );

        serial_write_string(
            "\nerror         = "
        );

        serial_write_hex64(
            frame->error_code
        );

        serial_write_string(
            "\nrip           = "
        );

        serial_write_hex64(
            frame->rip
        );

        serial_write_string(
            "\ncs            = "
        );

        serial_write_hex64(
            frame->cs
        );

        serial_write_string(
            "\nrflags        = "
        );

        serial_write_hex64(
            frame->rflags
        );

        serial_write_string(
            "\n"
        );

        serial_write_string(
            "access        = "
        );

        serial_write_string(
            (frame->error_code & 0x2ULL)
                ? "WRITE"
                : "READ"
        );

        serial_write_string(
            "\nmode          = "
        );

        serial_write_string(
            (frame->error_code & 0x4ULL)
                ? "USER"
                : "KERNEL"
        );

        serial_write_string(
            "\npresent       = "
        );

        serial_write_string(
            (frame->error_code & 0x1ULL)
                ? "YES"
                : "NO"
        );

        serial_write_string(
            "\n"
        );
    }

    serial_write_string(
        "============================================================\n"
        "[BITEOS] SYSTEM HALTED\n"
        "============================================================\n"
    );

    panic_vga_write_at(
        19,
        2,
        "SYSTEM HALTED"
    );

    for (;;)
    {
        __asm__ __volatile__(
            "hlt"
        );
    }
}