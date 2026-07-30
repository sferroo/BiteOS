#include "vga.h"

#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define VGA_MEMORY ((volatile char*)0xB8000)
#define VGA_DEFAULT_COLOR 0x07

void vga_clear(void)
{
    volatile char* video = VGA_MEMORY;
    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        video[i * 2]     = ' ';
        video[i * 2 + 1] = VGA_DEFAULT_COLOR;
    }
}

void vga_print_color(const char* str, unsigned char color)
{
    volatile char* video = VGA_MEMORY;
    int i = 0;
    while (str[i] != '\0') {
        video[i * 2]     = str[i];
        video[i * 2 + 1] = color;
        i++;
    }
}

void vga_print(const char* str)
{
    vga_print_color(str, VGA_DEFAULT_COLOR);
}