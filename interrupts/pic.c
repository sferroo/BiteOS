#include "pic.h"
#include "io.h"

#define PIC1_COMMAND 0x20
#define PIC1_DATA    0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA    0xA1

#define ICW1_INIT 0x10
#define ICW1_ICW4 0x01
#define ICW4_8086 0x01
#define PIC_EOI   0x20
#define PIC_READ_ISR 0x0B

void pic_remap(void)
{
    uint8_t mask1 = inb(PIC1_DATA);
    uint8_t mask2 = inb(PIC2_DATA);

    outb(PIC1_COMMAND, ICW1_INIT | ICW1_ICW4);
    io_wait();
    outb(PIC2_COMMAND, ICW1_INIT | ICW1_ICW4);
    io_wait();

    outb(PIC1_DATA, 0x20);   // IRQ master rimappati a partire dal vettore 32
    io_wait();
    outb(PIC2_DATA, 0x28);   // IRQ slave rimappati a partire dal vettore 40
    io_wait();

    outb(PIC1_DATA, 0x04);   // dice al master: "lo slave è collegato sulla mia linea IRQ2"
    io_wait();
    outb(PIC2_DATA, 0x02);   // dice allo slave: "la mia identità in cascata è 2"
    io_wait();

    outb(PIC1_DATA, ICW4_8086);
    io_wait();
    outb(PIC2_DATA, ICW4_8086);
    io_wait();

    outb(PIC1_DATA, mask1);  // ripristina le maschere originali (nessun IRQ abilitato/disabilitato a forza)
    outb(PIC2_DATA, mask2);
}

void pic_send_eoi(uint8_t irq)
{
    if (irq >= 8) {
        outb(PIC2_COMMAND, PIC_EOI);   // se viene dallo slave, va confermato anche a lui
    }
    outb(PIC1_COMMAND, PIC_EOI);
}

void pic_clear_mask(uint8_t irq)
{
    if (irq < 8) {
        uint8_t mask = inb(PIC1_DATA);
        outb(PIC1_DATA, (uint8_t)(mask & ~(1U << irq)));
    } else if (irq < 16) {
        uint8_t mask = inb(PIC2_DATA);
        outb(PIC2_DATA, (uint8_t)(mask & ~(1U << (irq - 8))));
    }
}

int pic_is_spurious_irq(uint8_t irq)
{
    if (irq != 7 && irq != 15)
        return 0;

    outb(PIC1_COMMAND, PIC_READ_ISR);
    outb(PIC2_COMMAND, PIC_READ_ISR);
    uint16_t isr = (uint16_t)inb(PIC1_COMMAND) |
                   ((uint16_t)inb(PIC2_COMMAND) << 8);

    if (irq == 7 && (isr & (1U << 7)) == 0)
        return 1;

    if (irq == 15 && (isr & (1U << 15)) == 0) {
        /* The slave was not servicing IRQ15; acknowledge only master IRQ2. */
        outb(PIC1_COMMAND, PIC_EOI);
        return 1;
    }

    return 0;
}
