#ifndef SMP_H
#define SMP_H

#include <stdint.h>


/*
 * ============================================================
 * SMP initialization
 * ============================================================
 *
 * Initializes Symmetric Multi-Processing support.
 *
 * Phase 5.2:
 *
 *     BSP + first AP startup.
 *
 * Phase 5.3:
 *
 *     per-CPU initialization.
 *
 * ============================================================
 */

int smp_init(void);


/*
 * ============================================================
 * AP entry
 * ============================================================
 *
 * Entry point called by the AP trampoline after the AP
 * has entered 64-bit long mode.
 *
 * ============================================================
 */

void ap_entry(void);


/*
 * ============================================================
 * Scheduler startup gate
 * ============================================================
 *
 * CPU1 reaches ONLINE before the BSP has finished preparing
 * the scheduler.
 *
 * The AP therefore waits until the BSP explicitly publishes
 * scheduler readiness.
 *
 *     0 = scheduler not ready
 *     1 = scheduler ready
 *
 * ============================================================
 */


/*
 * Returns non-zero when the SMP scheduler startup gate
 * has been opened by the BSP.
 */

int smp_scheduler_is_ready(void);


/*
 * Publishes that the scheduler is ready for AP execution.
 *
 * The BSP must call this only after:
 *
 *     - scheduler threads have been created
 *     - thread affinity has been configured
 *     - threads have been inserted into their CPU runqueues
 *
 * ============================================================
 */

void smp_scheduler_set_ready(void);


#endif