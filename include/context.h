#ifndef CONTEXT_H
#define CONTEXT_H

#include <stdint.h>


/*
 * ============================================================
 * Segment selectors
 * ============================================================
 */

#define CONTEXT_KERNEL_CS 0x08ULL
#define CONTEXT_KERNEL_SS 0x10ULL

#define CONTEXT_USER_CS   0x2BULL
#define CONTEXT_USER_SS   0x33ULL


/*
 * ============================================================
 * Default RFLAGS
 * ============================================================
 */

#define CONTEXT_DEFAULT_RFLAGS 0x202ULL


/*
 * ============================================================
 * CPU Context
 * ============================================================
 *
 * This structure represents the CPU state saved by the
 * current interrupt/context-switch ABI.
 *
 * IMPORTANT:
 *
 * The memory layout is shared with Assembly.
 * Do NOT reorder, remove, or insert fields without updating
 * the Assembly context-switch code.
 */

typedef struct __attribute__((packed))
{
    uint64_t rax;
    uint64_t rbx;
    uint64_t rcx;
    uint64_t rdx;

    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;

    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r11;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;

    uint64_t vector;
    uint64_t error_code;

    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;

} cpu_context_t;


/*
 * ============================================================
 * CPU Context size
 * ============================================================
 *
 * 20 fields × 8 bytes = 160 bytes.
 */

#define CPU_CONTEXT_SIZE 160ULL


/*
 * ============================================================
 * CPU Context offsets
 * ============================================================
 *
 * These offsets MUST remain synchronized with
 * kernel/context_switch.asm.
 */

#define CPU_CONTEXT_RAX_OFFSET        0ULL
#define CPU_CONTEXT_RBX_OFFSET        8ULL
#define CPU_CONTEXT_RCX_OFFSET       16ULL
#define CPU_CONTEXT_RDX_OFFSET       24ULL

#define CPU_CONTEXT_RSI_OFFSET       32ULL
#define CPU_CONTEXT_RDI_OFFSET       40ULL
#define CPU_CONTEXT_RBP_OFFSET       48ULL

#define CPU_CONTEXT_R8_OFFSET        56ULL
#define CPU_CONTEXT_R9_OFFSET        64ULL
#define CPU_CONTEXT_R10_OFFSET       72ULL
#define CPU_CONTEXT_R11_OFFSET       80ULL
#define CPU_CONTEXT_R12_OFFSET       88ULL
#define CPU_CONTEXT_R13_OFFSET       96ULL
#define CPU_CONTEXT_R14_OFFSET      104ULL
#define CPU_CONTEXT_R15_OFFSET      112ULL

#define CPU_CONTEXT_VECTOR_OFFSET    120ULL
#define CPU_CONTEXT_ERROR_OFFSET     128ULL

#define CPU_CONTEXT_RIP_OFFSET       136ULL
#define CPU_CONTEXT_CS_OFFSET        144ULL
#define CPU_CONTEXT_RFLAGS_OFFSET    152ULL


/*
 * ============================================================
 * Compile-time layout validation
 * ============================================================
 *
 * If the structure changes accidentally, compilation stops.
 * This prevents C and Assembly from disagreeing about the
 * memory layout.
 */

_Static_assert(
    sizeof(cpu_context_t) == CPU_CONTEXT_SIZE,
    "cpu_context_t must be exactly 160 bytes"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rax) ==
    CPU_CONTEXT_RAX_OFFSET,
    "Invalid RAX offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rbx) ==
    CPU_CONTEXT_RBX_OFFSET,
    "Invalid RBX offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rcx) ==
    CPU_CONTEXT_RCX_OFFSET,
    "Invalid RCX offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rdx) ==
    CPU_CONTEXT_RDX_OFFSET,
    "Invalid RDX offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rsi) ==
    CPU_CONTEXT_RSI_OFFSET,
    "Invalid RSI offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rdi) ==
    CPU_CONTEXT_RDI_OFFSET,
    "Invalid RDI offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rbp) ==
    CPU_CONTEXT_RBP_OFFSET,
    "Invalid RBP offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r8) ==
    CPU_CONTEXT_R8_OFFSET,
    "Invalid R8 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r9) ==
    CPU_CONTEXT_R9_OFFSET,
    "Invalid R9 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r10) ==
    CPU_CONTEXT_R10_OFFSET,
    "Invalid R10 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r11) ==
    CPU_CONTEXT_R11_OFFSET,
    "Invalid R11 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r12) ==
    CPU_CONTEXT_R12_OFFSET,
    "Invalid R12 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r13) ==
    CPU_CONTEXT_R13_OFFSET,
    "Invalid R13 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r14) ==
    CPU_CONTEXT_R14_OFFSET,
    "Invalid R14 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, r15) ==
    CPU_CONTEXT_R15_OFFSET,
    "Invalid R15 offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, vector) ==
    CPU_CONTEXT_VECTOR_OFFSET,
    "Invalid vector offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, error_code) ==
    CPU_CONTEXT_ERROR_OFFSET,
    "Invalid error_code offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rip) ==
    CPU_CONTEXT_RIP_OFFSET,
    "Invalid RIP offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, cs) ==
    CPU_CONTEXT_CS_OFFSET,
    "Invalid CS offset"
);

_Static_assert(
    __builtin_offsetof(cpu_context_t, rflags) ==
    CPU_CONTEXT_RFLAGS_OFFSET,
    "Invalid RFLAGS offset"
);


/*
 * ============================================================
 * Context initialization
 * ============================================================
 */

void context_init(
    cpu_context_t *context,
    uint64_t rip,
    uint64_t stack_top
);


/*
 * Initialize a Ring 3 context.
 */

void context_init_user(
    cpu_context_t *context,
    uint64_t rip,
    uint64_t rsp
);


/*
 * Clear context.
 */

void context_clear(
    cpu_context_t *context
);


/*
 * Self-test.
 */

int context_self_test(void);

#endif