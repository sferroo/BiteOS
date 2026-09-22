#ifndef PANIC_H
#define PANIC_H

#include <stdint.h>

#include "context.h"

/*
 * Kernel panic semplice.
 */
void panic(const char *message);

/*
 * Kernel panic con contesto CPU.
 *
 * Usato dagli exception handler quando abbiamo
 * a disposizione il frame salvato dall'assembly.
 */
void panic_context(
    const char *message,
    const cpu_context_t *frame
);

/*
 * Page Fault panic.
 *
 * Stampa anche CR2 e interpreta l'error code.
 */
void panic_page_fault(
    const cpu_context_t *frame,
    uint64_t fault_address
);

#endif