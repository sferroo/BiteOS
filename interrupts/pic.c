#include "pic.h"
#include "io.h"

#define PIC1_COMMAND  0x20U
#define PIC1_DATA     0x21U
#define PIC2_COMMAND  0xA0U
#define PIC2_DATA     0xA1U

#define ICW1_INIT     0x10U
#define ICW1_ICW4     0x01U
#define ICW4_8086     0x01U

#define PIC_EOI       0x20U
#define PIC_READ_ISR  0x0BU

#define PIC_MASK_ALL  0xFFU


/*
 * ========================================================
 * PIC Remap
 * ========================================================
 *
 * Master:
 *     IRQ0-7  -> vectors 32-39
 *
 * Slave:
 *     IRQ8-15 -> vectors 40-47
 *
 * After remapping every IRQ remains masked.
 * Individual IRQs are enabled explicitly by the kernel.
 */

void pic_remap(void)
{
    outb(
        PIC1_COMMAND,
        ICW1_INIT | ICW1_ICW4
    );

    io_wait();

    outb(
        PIC2_COMMAND,
        ICW1_INIT | ICW1_ICW4
    );

    io_wait();


    /*
     * Vector offsets.
     */

    outb(
        PIC1_DATA,
        0x20U
    );

    io_wait();

    outb(
        PIC2_DATA,
        0x28U
    );

    io_wait();


    /*
     * Cascade configuration.
     *
     * Master IRQ2 -> Slave.
     */

    outb(
        PIC1_DATA,
        0x04U
    );

    io_wait();

    outb(
        PIC2_DATA,
        0x02U
    );

    io_wait();


    /*
     * 8086/88 mode.
     */

    outb(
        PIC1_DATA,
        ICW4_8086
    );

    io_wait();

    outb(
        PIC2_DATA,
        ICW4_8086
    );

    io_wait();


    /*
     * Start with every IRQ masked.
     *
     * The kernel explicitly unmasks IRQs when ready.
     */

    outb(
        PIC1_DATA,
        PIC_MASK_ALL
    );

    outb(
        PIC2_DATA,
        PIC_MASK_ALL
    );
}


/*
 * ========================================================
 * End Of Interrupt
 * ========================================================
 */

void pic_send_eoi(uint8_t irq)
{
    if (irq >= 8U)
    {
        outb(
            PIC2_COMMAND,
            PIC_EOI
        );
    }

    outb(
        PIC1_COMMAND,
        PIC_EOI
    );
}


/*
 * ========================================================
 * Unmask IRQ
 * ========================================================
 */

void pic_clear_mask(uint8_t irq)
{
    if (irq < 8U)
    {
        uint8_t mask =
            inb(PIC1_DATA);

        mask &= (uint8_t)~(1U << irq);

        outb(
            PIC1_DATA,
            mask
        );

        return;
    }

    if (irq < 16U)
    {
        uint8_t mask =
            inb(PIC2_DATA);

        mask &= (uint8_t)~(1U << (irq - 8U));

        outb(
            PIC2_DATA,
            mask
        );
    }
}


/*
 * ========================================================
 * Read IRQ mask state
 * ========================================================
 *
 * Returns:
 *
 *     1 = masked
 *     0 = unmasked
 */

uint8_t pic_get_mask(uint8_t irq)
{
    if (irq < 8U)
    {
        return (uint8_t)(
            (inb(PIC1_DATA) >> irq) & 1U
        );
    }

    if (irq < 16U)
    {
        return (uint8_t)(
            (inb(PIC2_DATA) >> (irq - 8U)) & 1U
        );
    }

    return 1U;
}


/*
 * ========================================================
 * Spurious IRQ detection
 * ========================================================
 */

int pic_is_spurious_irq(uint8_t irq)
{
    if (irq != 7U &&
        irq != 15U)
    {
        return 0;
    }


    /*
     * Read In-Service Register.
     */

    outb(
        PIC1_COMMAND,
        PIC_READ_ISR
    );

    outb(
        PIC2_COMMAND,
        PIC_READ_ISR
    );


    uint16_t isr =
        (uint16_t)inb(PIC1_COMMAND) |
        ((uint16_t)inb(PIC2_COMMAND) << 8);


    /*
     * Master IRQ7.
     */

    if (irq == 7U &&
        (isr & (1U << 7)) == 0)
    {
        return 1;
    }


    /*
     * Slave IRQ15.
     *
     * The slave was not servicing IRQ15.
     * Acknowledge only the cascade IRQ2 on the master.
     */

    if (irq == 15U &&
        (isr & (1U << 15)) == 0)
    {
        outb(
            PIC1_COMMAND,
            PIC_EOI
        );

        return 1;
    }


    return 0;
}