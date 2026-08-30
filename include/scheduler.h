#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "context.h"
#include "thread.h"

void scheduler_init(void);
int scheduler_add_thread(thread_t *thread);
int scheduler_remove_thread(thread_t *thread);
thread_t *scheduler_current(void);
thread_t *scheduler_next(void);

/* Called from IRQ0 with the fully saved current CPU frame. */
cpu_context_t *scheduler_tick(cpu_context_t *current_frame);

#endif
