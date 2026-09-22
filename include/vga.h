#ifndef VGA_H
#define VGA_H

#include <stdint.h>

void vga_clear(void);

void vga_print(const char* str);

void vga_print_color(
    const char* str,
    unsigned char color
);

void vga_put_at(
    uint8_t x,
    uint8_t y,
    char c,
    unsigned char color
);

void vga_print_at(
    uint8_t x,
    uint8_t y,
    const char* str,
    unsigned char color
);

void vga_fill_line(
    uint8_t y,
    unsigned char color
);

#endif