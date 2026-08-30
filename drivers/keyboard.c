#include "keyboard.h"
#include "io.h"

#define KEYBOARD_DATA_PORT 0x60
#define KEYBOARD_BUFFER_SIZE 64

static const char keymap[128] = {
    [2] = '1', [3] = '2', [4] = '3', [5] = '4', [6] = '5',
    [7] = '6', [8] = '7', [9] = '8', [10] = '9', [11] = '0',
    [12] = '-', [13] = '=', [14] = '\b', [15] = '\t',
    [16] = 'q', [17] = 'w', [18] = 'e', [19] = 'r', [20] = 't',
    [21] = 'y', [22] = 'u', [23] = 'i', [24] = 'o', [25] = 'p',
    [26] = '[', [27] = ']', [28] = '\n',
    [30] = 'a', [31] = 's', [32] = 'd', [33] = 'f', [34] = 'g',
    [35] = 'h', [36] = 'j', [37] = 'k', [38] = 'l', [39] = ';',
    [40] = '\'', [41] = '`', [43] = '\\',
    [44] = 'z', [45] = 'x', [46] = 'c', [47] = 'v', [48] = 'b',
    [49] = 'n', [50] = 'm', [51] = ',', [52] = '.', [53] = '/',
    [57] = ' '
};

static char buffer[KEYBOARD_BUFFER_SIZE];
static uint8_t read_index;
static uint8_t write_index;

void keyboard_init(void)
{
    read_index = 0;
    write_index = 0;
}

void keyboard_handler(void)
{
    uint8_t scancode = inb(KEYBOARD_DATA_PORT);
    if ((scancode & 0x80U) != 0)
        return;

    char character = keymap[scancode];
    if (character == 0)
        return;

    uint8_t next_write_index = (uint8_t)((write_index + 1) % KEYBOARD_BUFFER_SIZE);
    if (next_write_index != read_index) {
        buffer[write_index] = character;
        write_index = next_write_index;
    }
}

char keyboard_read_char(void)
{
    if (read_index == write_index)
        return 0;

    char character = buffer[read_index];
    read_index = (uint8_t)((read_index + 1) % KEYBOARD_BUFFER_SIZE);
    return character;
}
