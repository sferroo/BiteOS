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

    /*
     * stack_top is reserved for the future initial kernel
     * stack construction.
     */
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
     * No hardware interrupt/error code is associated with
     * a freshly created context.
     */

    context->vector = 0;
    context->error_code = 0;


    /*
     * User instruction pointer.
     */

    context->rip = rip;


    /*
     * Ring 3 code selector.
     */

    context->cs = CONTEXT_USER_CS;


    /*
     * Interrupts enabled.
     */

    context->rflags = CONTEXT_DEFAULT_RFLAGS;


    /*
     * The current 160-byte context does not contain the
     * privilege-transition RSP/SS pair.
     *
     * Those fields belong to the future Ring 3 return frame.
     */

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
 * Layout self-test
 * ============================================================
 */

static int context_layout_self_test(void)
{
    serial_write_string(
        "CONTEXT: layout self-test\n"
    );


    if (sizeof(cpu_context_t) != CPU_CONTEXT_SIZE)
    {
        serial_write_string(
            "CONTEXT: size FAILED\n"
        );

        return -1;
    }


    if (__builtin_offsetof(cpu_context_t, rax) !=
        CPU_CONTEXT_RAX_OFFSET)
    {
        serial_write_string(
            "CONTEXT: RAX offset FAILED\n"
        );

        return -1;
    }


    if (__builtin_offsetof(cpu_context_t, r15) !=
        CPU_CONTEXT_R15_OFFSET)
    {
        serial_write_string(
            "CONTEXT: R15 offset FAILED\n"
        );

        return -1;
    }


    if (__builtin_offsetof(cpu_context_t, vector) !=
        CPU_CONTEXT_VECTOR_OFFSET)
    {
        serial_write_string(
            "CONTEXT: vector offset FAILED\n"
        );

        return -1;
    }


    if (__builtin_offsetof(cpu_context_t, error_code) !=
        CPU_CONTEXT_ERROR_OFFSET)
    {
        serial_write_string(
            "CONTEXT: error offset FAILED\n"
        );

        return -1;
    }


    if (__builtin_offsetof(cpu_context_t, rip) !=
        CPU_CONTEXT_RIP_OFFSET)
    {
        serial_write_string(
            "CONTEXT: RIP offset FAILED\n"
        );

        return -1;
    }


    if (__builtin_offsetof(cpu_context_t, cs) !=
        CPU_CONTEXT_CS_OFFSET)
    {
        serial_write_string(
            "CONTEXT: CS offset FAILED\n"
        );

        return -1;
    }


    if (__builtin_offsetof(cpu_context_t, rflags) !=
        CPU_CONTEXT_RFLAGS_OFFSET)
    {
        serial_write_string(
            "CONTEXT: RFLAGS offset FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CONTEXT: layout -> OK\n"
    );

    return 0;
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


    /*
     * Verify C/Assembly layout first.
     */

    if (context_layout_self_test() != 0)
        return -1;


    cpu_context_t kernel_context;
    cpu_context_t user_context;


    /*
     * ========================================================
     * Kernel context
     * ========================================================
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


    if (kernel_context.rip !=
        0xFFFFFFFF80001000ULL)
    {
        serial_write_string(
            "CONTEXT: kernel RIP FAILED\n"
        );

        return -1;
    }


    if (kernel_context.rflags !=
        CONTEXT_DEFAULT_RFLAGS)
    {
        serial_write_string(
            "CONTEXT: kernel RFLAGS FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CONTEXT: kernel segments -> OK\n"
    );


    /*
     * ========================================================
     * User context
     * ========================================================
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


    if (user_context.rflags !=
        CONTEXT_DEFAULT_RFLAGS)
    {
        serial_write_string(
            "CONTEXT: user RFLAGS FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CONTEXT: user segments -> OK\n"
    );


    /*
     * ========================================================
     * Clear
     * ========================================================
     */

    context_clear(
        &user_context
    );


    if (user_context.rip != 0 ||
        user_context.cs != 0 ||
        user_context.vector != 0 ||
        user_context.error_code != 0 ||
        user_context.rflags != 0)
    {
        serial_write_string(
            "CONTEXT: clear FAILED\n"
        );

        return -1;
    }


    serial_write_string(
        "CONTEXT: clear -> OK\n"
    );


    serial_write_string(
        "CONTEXT: self-test OK\n"
    );

    return 0;
}