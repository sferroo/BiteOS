#include "context.h"
#include "serial.h"


/*
 * ============================================================
 * Kernel context
 * ============================================================
 */

void context_init(
    cpu_context_t *context,
    uint64_t rip,
    uint64_t stack_top
)
{
    if (context == 0)
        return;

    (void)stack_top;


    context->rax = 0;
    context->rbx = 0;
    context->rcx = 0;
    context->rdx = 0;

    context->rsi = 0;
    context->rdi = 0;
    context->rbp = 0;

    context->r8 = 0;
    context->r9 = 0;
    context->r10 = 0;
    context->r11 = 0;
    context->r12 = 0;
    context->r13 = 0;
    context->r14 = 0;
    context->r15 = 0;


    context->vector = 0;
    context->error_code = 0;
    context->rip = rip;
    context->cs = CONTEXT_KERNEL_CS;
    context->rflags = CONTEXT_DEFAULT_RFLAGS;
}


/*
 * ============================================================
 * User context
 * ============================================================
 */

void context_init_user(
    cpu_context_t *context,
    uint64_t rip,
    uint64_t rsp
)
{
    if (context == 0)
        return;


    context->rax = 0;
    context->rbx = 0;
    context->rcx = 0;
    context->rdx = 0;

    context->rsi = 0;
    context->rdi = 0;
    context->rbp = 0;

    context->r8 = 0;
    context->r9 = 0;
    context->r10 = 0;
    context->r11 = 0;
    context->r12 = 0;
    context->r13 = 0;
    context->r14 = 0;
    context->r15 = 0;


    /*
     * User RIP.
     */

    context->vector = 0;
    context->error_code = 0;
    context->rip = rip;


    /*
     * Ring 3 code selector.
     */

    context->cs =
        CONTEXT_USER_CS;


    /*
     * Interrupts enabled.
     */

    context->rflags =
        CONTEXT_DEFAULT_RFLAGS;


    /*
     * User stack.
     */

    /* Ring 3 RSP/SS live in the future user-return frame, not this
     * kernel-only context layout. */
    (void)rsp;
}


/*
 * ============================================================
 * Clear
 * ============================================================
 */

void context_clear(
    cpu_context_t *context
)
{
    if (context == 0)
        return;


    context->rax = 0;
    context->rbx = 0;
    context->rcx = 0;
    context->rdx = 0;

    context->rsi = 0;
    context->rdi = 0;
    context->rbp = 0;

    context->r8 = 0;
    context->r9 = 0;
    context->r10 = 0;
    context->r11 = 0;
    context->r12 = 0;
    context->r13 = 0;
    context->r14 = 0;
    context->r15 = 0;

    context->vector = 0;
    context->error_code = 0;
    context->rip = 0;
    context->cs = 0;
    context->rflags = 0;
}


/*
 * ============================================================
 * Self-test
 * ============================================================
 */

int context_self_test(void)
{
    serial_write_string(
        "CONTEXT: self-test\n"
    );


    cpu_context_t kernel_context;
    cpu_context_t user_context;


    /*
     * Kernel context.
     */

    context_init(
        &kernel_context,
        0xFFFFFFFF80001000ULL,
        0xFFFFFFFF80010000ULL
    );


    if (kernel_context.cs !=
        CONTEXT_KERNEL_CS)
    {
        serial_write_string(
            "CONTEXT: kernel CS FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CONTEXT: kernel segments -> OK\n"
    );


    /*
     * User context.
     */

    context_init_user(
        &user_context,
        0x00400000ULL,
        0x00800000ULL
    );


    if (user_context.cs !=
        CONTEXT_USER_CS)
    {
        serial_write_string(
            "CONTEXT: user CS FAILED\n"
        );

        return -1;
    }


    if (user_context.rip !=
        0x00400000ULL)
    {
        serial_write_string(
            "CONTEXT: user RIP FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CONTEXT: user segments -> OK\n"
    );


    /*
     * Clear.
     */

    context_clear(
        &user_context
    );


    if (user_context.rip != 0 ||
        user_context.cs != 0 ||
        user_context.vector != 0)
    {
        serial_write_string(
            "CONTEXT: clear FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CONTEXT: self-test OK\n"
    );


    return 0;
}
