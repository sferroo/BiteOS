#include "scheduler.h"

#include "address_space.h"
#include "process.h"
#include "serial.h"

#define SCHEDULER_MAX_THREADS THREAD_MAX

static thread_t *run_queue[SCHEDULER_MAX_THREADS];
static uint64_t run_queue_count;
static uint64_t cursor;
static thread_t *running_thread;

void scheduler_init(void)
{
    for (uint64_t i = 0; i < SCHEDULER_MAX_THREADS; i++)
        run_queue[i] = 0;

    run_queue_count = 0;
    cursor = 0;
    running_thread = 0;
    serial_write_string("Scheduler pronto\n");
}

int scheduler_add_thread(thread_t *thread)
{
    if (thread == 0 || thread->state == THREAD_UNUSED ||
        thread->context == 0 || run_queue_count >= SCHEDULER_MAX_THREADS)
        return -1;

    for (uint64_t i = 0; i < run_queue_count; i++)
        if (run_queue[i] == thread)
            return -1;

    run_queue[run_queue_count++] = thread;
    return 0;
}

int scheduler_remove_thread(thread_t *thread)
{
    if (thread == 0 || thread == running_thread)
        return -1;

    for (uint64_t i = 0; i < run_queue_count; i++)
    {
        if (run_queue[i] == thread)
        {
            for (uint64_t j = i + 1; j < run_queue_count; j++)
                run_queue[j - 1] = run_queue[j];
            run_queue[--run_queue_count] = 0;
            if (cursor >= run_queue_count)
                cursor = 0;
            return 0;
        }
    }

    return -1;
}

thread_t *scheduler_current(void)
{
    return running_thread;
}

thread_t *scheduler_next(void)
{
    if (run_queue_count == 0)
        return 0;

    for (uint64_t checked = 0; checked < run_queue_count; checked++)
    {
        thread_t *candidate = run_queue[cursor];
        cursor = (cursor + 1) % run_queue_count;

        if (candidate != 0 && candidate->state == THREAD_READY)
            return candidate;
    }

    return 0;
}

cpu_context_t *scheduler_tick(cpu_context_t *current_frame)
{
    if (running_thread != 0 && current_frame != 0)
    {
        /* The frame stays on its owning kernel stack.  Keeping its exact
         * address preserves interrupted C call frames below it. */
        running_thread->context = current_frame;
        if (running_thread->state == THREAD_RUNNING)
            running_thread->state = THREAD_READY;
    }

    thread_t *next = scheduler_next();
    if (next == 0)
    {
        if (running_thread != 0 && running_thread->state == THREAD_READY)
            running_thread->state = THREAD_RUNNING;
        return 0;
    }

    if (next == running_thread)
    {
        next->state = THREAD_RUNNING;
        return 0;
    }

    if (next->process != 0)
        (void)process_set_current(next->process);

    running_thread = next;
    if (thread_set_current(next) != 0)
    {
        running_thread = 0;
        return 0;
    }

    /* CR3 remains unchanged in this milestone.  Existing address spaces
     * copy kernel PML4 entries only at creation, while thread stacks are
     * mapped later.  Changing CR3 here would therefore make a newly mapped
     * kernel stack disappear in an older address space.  The future fix is
     * to propagate dynamic kernel mappings (or map stacks per address space)
     * before switching CR3. */

    return next->context;
}
