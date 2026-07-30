#ifndef VGA_H
#define VGA_H

void vga_clear(void);
void vga_print(const char* str);
void vga_print_color(const char* str, unsigned char color);

#endif