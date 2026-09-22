#include "vga.h"

#define VGA_WIDTH  80
#define VGA_HEIGHT 25

#define VGA_MEMORY ((volatile char*)0xB8000)

#define VGA_DEFAULT_COLOR 0x07

void vga_clear(void)
{
    volatile char* video = VGA_MEMORY;

    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
    {
        video[i * 2]     = ' ';
        video[i * 2 + 1] = VGA_DEFAULT_COLOR;
    }
}

void vga_print_color(
    const char* str,
    unsigned char color
)
{
    volatile char* video = VGA_MEMORY;

    int i = 0;

    while (str[i] != '\0' && i < VGA_WIDTH)
    {
        video[i * 2]     = str[i];
        video[i * 2 + 1] = color;

        i++;
    }
}

void vga_print(const char* str)
{
    vga_print_color(
        str,
        VGA_DEFAULT_COLOR
    );
}

void vga_put_at(
    uint8_t x,
    uint8_t y,
    char c,
    unsigned char color
)
{
    if (x >= VGA_WIDTH || y >= VGA_HEIGHT)
        return;

    uint32_t offset =
        ((uint32_t)y * VGA_WIDTH + x) * 2;

    volatile char* video = VGA_MEMORY;

    video[offset]     = c;
    video[offset + 1] = color;
}

void vga_print_at(
    uint8_t x,
    uint8_t y,
    const char* str,
    unsigned char color
)
{
    if (str == 0)
        return;

    while (*str != '\0' && x < VGA_WIDTH)
    {
        vga_put_at(
            x,
            y,
            *str,
            color
        );

        x++;
        str++;
    }
}

void vga_fill_line(
    uint8_t y,
    unsigned char color
)
{
    if (y >= VGA_HEIGHT)
        return;

    for (uint8_t x = 0; x < VGA_WIDTH; x++)
    {
        vga_put_at(
            x,
            y,
            ' ',
            color
        );
    }
}