#ifndef HEAP_H
#define HEAP_H

#include <stdint.h>

/* Maps and verifies the kernel heap arena. */
int heap_init(void);
void *kmalloc(uint64_t size);
void kfree(void *pointer);

#endif
