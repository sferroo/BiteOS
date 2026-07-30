#include "panic.h"
#include "vga.h"
#include "serial.h"

void panic(const char* message)
{
    __asm__ __volatile__("cli");

    vga_clear();
    vga_print_color("!!! KERNEL PANIC !!!", 0x4F);   // riga 0: sfondo rosso, testo bianco

    volatile char* video = (volatile char*)0xB8000;
    int row2_offset = 80 * 2 * 2;   // riga 2, ogni cella = 2 byte, ogni riga = 80 celle
    int i = 0;
    while (message[i] != '\0') {
        video[row2_offset + i * 2]     = message[i];
        video[row2_offset + i * 2 + 1] = 0x4F;
        i++;
    }

    serial_write_string("KERNEL PANIC: ");
    serial_write_string(message);
    serial_write_string("\n");

    for (;;) {
        __asm__ __volatile__("hlt");
    }
}