#include "serial.h"
#include "io.h"
#include <stdint.h>

#define COM1 0x3F8

void serial_init(void)
{
    outb(COM1 + 1, 0x00);    // disabilita interrupt sulla porta seriale
    outb(COM1 + 3, 0x80);    // abilita DLAB per impostare il baud rate
    outb(COM1 + 0, 0x03);    // divisore basso -> 38400 baud
    outb(COM1 + 1, 0x00);    // divisore alto
    outb(COM1 + 3, 0x03);    // 8 bit dati, nessuna parità, 1 stop bit
    outb(COM1 + 2, 0xC7);    // abilita FIFO, la pulisce, soglia 14 byte
    outb(COM1 + 4, 0x0B);    // IRQ abilitati, RTS/DSR settati
}

static int serial_is_transmit_empty(void)
{
    return inb(COM1 + 5) & 0x20;
}

void serial_write_char(char c)
{
    while (!serial_is_transmit_empty());
    outb(COM1, (uint8_t)c);
}

void serial_write_string(const char* str)
{
    for (int i = 0; str[i] != '\0'; i++) {
        serial_write_char(str[i]);
    }
}