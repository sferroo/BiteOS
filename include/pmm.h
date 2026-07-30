#ifndef PMM_H
#define PMM_H

#include<stdio.h>

void pmm_init(void);

uint64_t pmm_alloc_page(void);

void pmm_free_page(uint64_t address);

#endif