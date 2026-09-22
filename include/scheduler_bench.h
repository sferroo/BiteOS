#ifndef SCHEDULER_BENCH_H
#define SCHEDULER_BENCH_H

#include <stdint.h>

/*
 * Run the scheduler benchmark and priority tests.
 *
 * Returns:
 *   0  -> all tests passed
 *  -1  -> test failure
 */
int scheduler_benchmark_run(void);

#endif