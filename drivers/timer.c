#include "timer.h"
#include "io.h"

#define PIT_COMMAND_PORT 0x43
#define PIT_CHANNEL0_PORT 0x40
#define PIT_INPUT_FREQUENCY 1193182U

static volatile uint64_t ticks;

void timer_init(uint32_t frequency)
{
    if (frequency == 0)
        return;

    uint32_t divisor = PIT_INPUT_FREQUENCY / frequency;
    if (divisor == 0)
        divisor = 1;
    if (divisor > 0xFFFFU)
        divisor = 0xFFFFU;

    outb(PIT_COMMAND_PORT, 0x36);
    outb(PIT_CHANNEL0_PORT, (uint8_t)(divisor & 0xFF));
    outb(PIT_CHANNEL0_PORT, (uint8_t)((divisor >> 8) & 0xFF));
    ticks = 0;
}

void timer_handler(void)
{
    ticks++;
}

uint64_t timer_ticks(void)
{
    return ticks;
}
