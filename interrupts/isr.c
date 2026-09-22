#include "isr.h"

#include <stdint.h>

#include "panic.h"
#include "pic.h"
#include "serial.h"
#include "timer.h"
#include "keyboard.h"
#include "scheduler.h"


/*
 * ============================================================
 * Exception messages
 * ============================================================
 */

static const char *exception_messages[32] =
{
    "Division by zero",
    "Debug",
    "Non maskable interrupt",
    "Breakpoint",
    "Overflow",
    "Bound range exceeded",
    "Invalid opcode",
    "Device not available",
    "Double fault",
    "Coprocessor segment overrun",
    "Invalid TSS",
    "Segment not present",
    "Stack-segment fault",
    "General protection fault",
    "Page fault",
    "Reserved",
    "x87 floating point exception",
    "Alignment check",
    "Machine check",
    "SIMD floating point exception",
    "Virtualization exception",
    "Control protection fault",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Security exception",
    "Reserved"
};


/*
 * ============================================================
 * Exception logger
 * ============================================================
 */

static void log_exception(
    const char *type,
    const interrupt_frame_t *frame
)
{
    if (type == 0 ||
        frame == 0)
    {
        return;
    }


    serial_write_string(
        "\n[EXCEPTION] "
    );

    serial_write_string(
        type
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "  vector = "
    );

    serial_write_hex64(
        frame->vector
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "  error  = "
    );

    serial_write_hex64(
        frame->error_code
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "  rip    = "
    );

    serial_write_hex64(
        frame->rip
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "  cs     = "
    );

    serial_write_hex64(
        frame->cs
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "  rflags = "
    );

    serial_write_hex64(
        frame->rflags
    );

    serial_write_string(
        "\n"
    );
}


/*
 * ============================================================
 * Detect user-mode interrupt
 * ============================================================
 */

int interrupt_from_user(
    const interrupt_frame_t *frame
)
{
    if (frame == 0)
        return 0;

    return
        (frame->cs & 0x3ULL) != 0;
}


/*
 * ============================================================
 * Page Fault handler
 * ============================================================
 */

static void page_fault_handler(
    interrupt_frame_t *frame
)
{
    uint64_t fault_address;


    /*
     * CR2 contains the virtual address that caused
     * the page fault.
     */

    __asm__ __volatile__(
        "mov %%cr2, %0"
        : "=r"(fault_address)
    );


    log_exception(
        "Page fault",
        frame
    );


    serial_write_string(
        "[PAGE_FAULT] address = "
    );

    serial_write_hex64(
        fault_address
    );

    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[PAGE_FAULT] reason = "
    );

    if ((frame->error_code & 0x1ULL) == 0)
    {
        serial_write_string(
            "not-present"
        );
    }
    else
    {
        serial_write_string(
            "protection-violation"
        );
    }


    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[PAGE_FAULT] access = "
    );

    if ((frame->error_code & 0x2ULL) != 0)
    {
        serial_write_string(
            "write"
        );
    }
    else
    {
        serial_write_string(
            "read"
        );
    }


    serial_write_string(
        "\n"
    );


    serial_write_string(
        "[PAGE_FAULT] mode = "
    );

    if ((frame->error_code & 0x4ULL) != 0)
    {
        serial_write_string(
            "user"
        );
    }
    else
    {
        serial_write_string(
            "kernel"
        );
    }


    serial_write_string(
        "\n"
    );


    if ((frame->error_code & 0x8ULL) != 0)
    {
        serial_write_string(
            "[PAGE_FAULT] reserved-bit violation\n"
        );
    }


    if ((frame->error_code & 0x10ULL) != 0)
    {
        serial_write_string(
            "[PAGE_FAULT] instruction-fetch violation\n"
        );
    }


    /*
     * Page faults are currently fatal.
     */

    panic_page_fault(
        frame,
        fault_address
    );
}


/*
 * ============================================================
 * CPU exception dispatcher
 * ============================================================
 */

void isr_handler(
    interrupt_frame_t *frame
)
{
    if (frame == 0)
    {
        panic(
            "NULL interrupt frame"
        );

        return;
    }


    /*
     * Page Fault.
     */

    if (frame->vector == 14)
    {
        page_fault_handler(
            frame
        );

        return;
    }


    /*
     * CPU exceptions.
     */

    if (frame->vector < 32)
    {
        const char *message =
            exception_messages[
                frame->vector
            ];


        log_exception(
            message,
            frame
        );


        panic_context(
            message,
            frame
        );

        return;
    }


    /*
     * Invalid exception vector.
     */

    panic_context(
        "Unknown CPU exception",
        frame
    );
}


/*
 * ============================================================
 * Hardware IRQ dispatcher
 * ============================================================
 */

scheduler_switch_t irq_handler(
    interrupt_frame_t *frame
)
{
    scheduler_switch_t no_switch =
    {
        .context = 0,
        .cr3 = 0
    };


    if (frame == 0)
    {
        panic(
            "NULL IRQ frame"
        );

        return no_switch;
    }


    /*
     * IRQ vectors are 32..47 after PIC remapping.
     */

    if (frame->vector < 32 ||
        frame->vector >= 48)
    {
        panic_context(
            "Invalid IRQ vector",
            frame
        );

        return no_switch;
    }


    uint64_t irq =
        frame->vector - 32;


    /*
     * Ignore spurious IRQs.
     */

    if (pic_is_spurious_irq(
            (uint8_t)irq))
    {
        return no_switch;
    }


    /*
     * ========================================================
     * Timer IRQ0
     * ========================================================
     */

    if (irq == 0)
    {
        timer_handler();


        /*
         * Send EOI before scheduler processing.
         */

        pic_send_eoi(
            (uint8_t)irq
        );


        /*
         * scheduler_tick() returns:
         *
         *     RAX = target context
         *     RDX = target CR3
         */

        return scheduler_tick(
            frame
        );
    }


    /*
     * ========================================================
     * Keyboard IRQ1
     * ========================================================
     */

    if (irq == 1)
    {
        keyboard_handler();
    }


    /*
     * ========================================================
     * Other IRQs
     * ========================================================
     */

    pic_send_eoi(
        (uint8_t)irq
    );


    return no_switch;
}