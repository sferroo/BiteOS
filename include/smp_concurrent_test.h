#ifndef SMP_CONCURRENT_TEST_H
#define SMP_CONCURRENT_TEST_H

#include <stdint.h>

/**
 * ============================================================
 * BiteOS SMP Concurrent Validation & Reschedule Suite
 * ============================================================
 *
 * Validates genuine concurrent multi-core scheduling on CPU0..CPU3:
 * 1. Direct Reschedule IPI Delivery (Vector 50) and Coalescing.
 * 2. 4-CPU Lockstep Hardware Concurrency Barrier (64 rounds).
 * 3. Remote Idle Wakeup Latency (IPI from HLT) with RDTSC profiling.
 * 4. Opposing-direction live migration under contention.
 * 5. Runqueue drain and clean teardown verification.
 */

void smp_concurrent_test_run(void);

#endif /* SMP_CONCURRENT_TEST_H */
