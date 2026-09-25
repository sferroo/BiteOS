#ifndef SERIAL_H
#define SERIAL_H

#include <stdint.h>

void serial_init(void);

void serial_write_char(
    char c
);

void serial_write_string(
    const char *str
);

void serial_write_buffer(
    const char *buf,
    uint64_t len
);


/*
 * ============================================================
 * SERIAL LOCKED WRITER
 * ============================================================
 *
 * Permette di comporre una riga atomica SMP:
 *
 *     uint64_t flags = serial_lock_begin();
 *
 *     serial_write_string_locked(...);
 *     serial_write_u64_locked(...);
 *     serial_write_hex64_locked(...);
 *
 *     serial_lock_end(flags);
 */

uint64_t serial_lock_begin(
    void
);

void serial_lock_end(
    uint64_t flags
);

void serial_write_string_locked(
    const char *str
);

void serial_write_u64_locked(
    uint64_t value
);

void serial_write_hex64_locked(
    uint64_t value
);

/*
 * API semplici per singoli valori.
 */

void serial_write_u64(
    uint64_t value
);

void serial_write_hex64(
    uint64_t value
);

#endif