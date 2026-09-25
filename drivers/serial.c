#include "serial.h"

#include "io.h"
#include "spinlock.h"

#include <stdint.h>

#define COM1 0x3F8

static spinlock_t serial_lock =
    SPINLOCK_INITIALIZER;

void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}

static int serial_is_transmit_empty(void)
{
    return inb(COM1 + 5) & 0x20;
}

/*
 * Scrive un carattere senza acquisire serial_lock.
 *
 * Deve essere usata solo quando il chiamante
 * possiede già serial_lock.
 */
static void serial_write_char_unlocked(char c)
{
    while (!serial_is_transmit_empty())
    {
        __asm__ __volatile__("pause");
    }

    outb(COM1, (uint8_t)c);
}

/*
 * API pubblica per scrivere un singolo carattere.
 *
 * Anche le chiamate provenienti direttamente
 * da ISR/panic sono quindi protette.
 */
void serial_write_char(char c)
{
    uint64_t flags =
        spin_lock_irqsave(&serial_lock);

    serial_write_char_unlocked(c);

    spin_unlock_irqrestore(
        &serial_lock,
        flags
    );
}

/*
 * Scrive una stringa come operazione atomica
 * rispetto agli altri writer della seriale.
 *
 * NON chiama serial_write_char(), perché
 * causerebbe un doppio lock.
 */
void serial_write_string(const char *str)
{
    if (str == 0)
        return;

    uint64_t flags =
        spin_lock_irqsave(&serial_lock);

    for (int i = 0; str[i] != '\0'; i++)
    {
        serial_write_char_unlocked(str[i]);
    }

    spin_unlock_irqrestore(
        &serial_lock,
        flags
    );
}

void serial_write_buffer(const char *buf, uint64_t len)
{
    if (buf == 0 || len == 0)
        return;

    uint64_t flags =
        spin_lock_irqsave(&serial_lock);

    for (uint64_t i = 0; i < len; i++)
    {
        serial_write_char_unlocked(buf[i]);
    }

    spin_unlock_irqrestore(
        &serial_lock,
        flags
    );
}


/*
 * ============================================================
 * SERIAL LOCKED WRITER
 * ============================================================
 *
 * Queste primitive permettono di costruire una riga composta
 * acquisendo serial_lock UNA SOLA VOLTA.
 *
 * Esempio:
 *
 *     uint64_t flags = serial_lock_begin();
 *
 *     serial_write_string_locked("[SCHED] CPU=");
 *     serial_write_u64_locked(cpu);
 *     serial_write_string_locked(" TID=");
 *     serial_write_u64_locked(tid);
 *     serial_write_string_locked("\n");
 *
 *     serial_lock_end(flags);
 *
 * In questo modo un'altra CPU non può inserirsi
 * tra una parte e l'altra della stessa riga.
 */

/*
 * Acquisisce il lock della seriale e disabilita
 * temporaneamente gli interrupt sulla CPU corrente.
 */
uint64_t serial_lock_begin(void)
{
    return spin_lock_irqsave(
        &serial_lock
    );
}

/*
 * Rilascia il lock e ripristina gli interrupt.
 */
void serial_lock_end(uint64_t flags)
{
    spin_unlock_irqrestore(
        &serial_lock,
        flags
    );
}

/*
 * Scrive una stringa senza acquisire il lock.
 *
 * Deve essere chiamata SOLO tra:
 *
 *     serial_lock_begin();
 *     ...
 *     serial_lock_end();
 */
void serial_write_string_locked(
    const char *str
)
{
    if (str == 0)
        return;

    for (int i = 0; str[i] != '\0'; i++)
    {
        serial_write_char_unlocked(
            str[i]
        );
    }
}

/*
 * Scrive un uint64_t senza acquisire il lock.
 */
void serial_write_u64_locked(
    uint64_t value
)
{
    char buffer[21];

    uint64_t i =
        sizeof(buffer) - 1;

    buffer[i] = '\0';

    if (value == 0)
    {
        serial_write_char_unlocked('0');
        return;
    }

    while (value != 0 &&
           i > 0)
    {
        buffer[--i] =
            (char)(
                '0' +
                (value % 10)
            );

        value /= 10;
    }

    serial_write_string_locked(
        &buffer[i]
    );
}

/*
 * Scrive un uint64_t in formato esadecimale:
 *
 *     0x0000000000000000
 *
 * senza acquisire il lock.
 */
void serial_write_hex64_locked(
    uint64_t value
)
{
    static const char digits[] =
        "0123456789ABCDEF";

    serial_write_char_unlocked('0');
    serial_write_char_unlocked('x');

    for (int i = 15; i >= 0; i--)
    {
        serial_write_char_unlocked(
            digits[
                (value >> (i * 4)) & 0xFULL
            ]
        );
    }
}

/*
 * API pubblica per scrivere un uint64_t.
 *
 * Utile quando non stiamo costruendo una riga composta.
 */
void serial_write_u64(
    uint64_t value
)
{
    uint64_t flags =
        serial_lock_begin();

    serial_write_u64_locked(
        value
    );

    serial_lock_end(
        flags
    );
}

/*
 * API pubblica per scrivere un uint64_t
 * in formato esadecimale.
 */
void serial_write_hex64(
    uint64_t value
)
{
    uint64_t flags =
        serial_lock_begin();

    serial_write_hex64_locked(
        value
    );

    serial_lock_end(
        flags
    );
}