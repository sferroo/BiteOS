#include "isr.h"
#include "panic.h"
#include "pic.h"
#include "serial.h"

static const char* exception_messages[32] = {
    "Division by zero", "Debug", "Non maskable interrupt", "Breakpoint",
    "Overflow", "Bound range exceeded", "Invalid opcode", "Device not available",
    "Double fault", "Coprocessor segment overrun", "Invalid TSS", "Segment not present",
    "Stack-segment fault", "General protection fault", "Page fault", "Reserved",
    "x87 floating point exception", "Alignment check", "Machine check",
    "SIMD floating point exception", "Virtualization exception", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "Security exception", "Reserved"
};

void isr_handler(registers_t* regs)
{
    serial_write_string("Eccezione CPU ricevuta\n");

    if (regs->int_no < 32) {
        panic(exception_messages[regs->int_no]);
    } else {
        panic("Eccezione sconosciuta");
    }
}

void irq_handler(registers_t* regs)
{
    uint64_t irq = regs->int_no - 32;

    // nessun driver registrato ancora: per ora ci limitiamo a confermare l'IRQ al PIC
    pic_send_eoi((uint8_t)irq);
}