#include "isr.h"
#include "panic.h"
#include "pic.h"
#include "serial.h"
#include "timer.h"
#include "keyboard.h"
#include "scheduler.h"

static const char* exception_messages[32] = {
    "Division by zero", "Debug", "Non maskable interrupt", "Breakpoint",
    "Overflow", "Bound range exceeded", "Invalid opcode", "Device not available",
    "Double fault", "Coprocessor segment overrun", "Invalid TSS", "Segment not present",
    "Stack-segment fault", "General protection fault", "Page fault", "Reserved",
    "x87 floating point exception", "Alignment check", "Machine check",
    "SIMD floating point exception", "Virtualization exception", "Control protection fault",
    "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "Security exception", "Reserved"
};

static void serial_write_hex64(uint64_t value)
{
    static const char digits[] = "0123456789ABCDEF";

    serial_write_string("0x");
    for (int shift = 60; shift >= 0; shift -= 4)
        serial_write_char(digits[(value >> shift) & 0xFU]);
}

static uint64_t read_current_rsp(void)
{
    uint64_t rsp;
    __asm__ __volatile__("mov %%rsp, %0" : "=r"(rsp));
    return rsp;
}

static void log_exception(const char *type, const interrupt_frame_t *frame)
{
    serial_write_string("[EXCEPTION] type=");
    serial_write_string(type);
    serial_write_string(" vector=");
    serial_write_hex64(frame->vector);
    serial_write_string(" error=");
    serial_write_hex64(frame->error_code);
    serial_write_string(" rip=");
    serial_write_hex64(frame->rip);
    serial_write_string(" cs=");
    serial_write_hex64(frame->cs);
    serial_write_string(" rflags=");
    serial_write_hex64(frame->rflags);
    serial_write_string(" rsp(current)=");
    serial_write_hex64(read_current_rsp());
    serial_write_string("\n");
}

static void page_fault_handler(interrupt_frame_t *frame)
{
    uint64_t fault_address;
    __asm__ __volatile__("mov %%cr2, %0" : "=r"(fault_address));

    log_exception("Page fault", frame);
    serial_write_string("PAGE FAULT: address=");
    serial_write_hex64(fault_address);
    serial_write_string(" rip=");
    serial_write_hex64(frame->rip);
    serial_write_string(" error=");
    serial_write_hex64(frame->error_code);
    serial_write_string(" [");
    serial_write_string((frame->error_code & 0x1U) ? "protection" : "not-present");
    serial_write_string((frame->error_code & 0x2U) ? ",write" : ",read");
    serial_write_string((frame->error_code & 0x4U) ? ",user" : ",kernel");
    if ((frame->error_code & 0x8U) != 0)
        serial_write_string(",reserved-bit");
    if ((frame->error_code & 0x10U) != 0)
        serial_write_string(",instruction-fetch");
    serial_write_string("]\n");

    /* Demand paging and user-fault recovery will be added with process VMMs. */
    panic("Page fault");
}

int interrupt_from_user(const interrupt_frame_t *frame)
{
    return (frame->cs & 0x3U) != 0;
}

void isr_handler(interrupt_frame_t *frame)
{
    if (frame->vector == 14) {
        page_fault_handler(frame);
        return;
    }

    if (frame->vector < 32) {
        log_exception(exception_messages[frame->vector], frame);
        panic(exception_messages[frame->vector]);
    } else {
        log_exception("Unknown exception", frame);
        panic("Eccezione sconosciuta");
    }
}

interrupt_frame_t *irq_handler(interrupt_frame_t *frame)
{
    if (frame->vector < 32 || frame->vector >= 48) {
        panic("Invalid IRQ vector");
        return 0;
    }

    uint64_t irq = frame->vector - 32;
    if (pic_is_spurious_irq((uint8_t)irq))
        return 0;

    if (irq == 0) {
        timer_handler();
        pic_send_eoi((uint8_t)irq);
        return scheduler_tick(frame);
    } else if (irq == 1) {
        keyboard_handler();
    }

    pic_send_eoi((uint8_t)irq);
    return 0;
}
