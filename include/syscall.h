#ifndef SYSCALL_H
#define SYSCALL_H

#include <stdint.h>
#include <stddef.h>

#include "context.h"
#include "scheduler.h"

/*
 * ============================================================
 * BiteOS Syscall Architecture - Minimum ABI
 * ============================================================
 *
 * Vector:
 *   0x80 (128) - IDT Interrupt Gate with DPL = 3
 *
 * Register ABI (calling convention from Ring 3):
 *   RAX = Syscall Number
 *   RDI = Argument 1
 *   RSI = Argument 2
 *   RDX = Argument 3 (reserved)
 *   R10 = Argument 4 (reserved)
 *   R8  = Argument 5 (reserved)
 *   R9  = Argument 6 (reserved)
 *
 * Return ABI:
 *   RAX = Return code:
 *           0: Success
 *         < 0: Error code (e.g. -EFAULT)
 *
 * Callee / Caller preservation:
 *   All general-purpose registers (RBX, RCX, RDX, RSI, RDI,
 *   RBP, R8-R15) are saved by PUSHALL and restored by POPALL,
 *   with RAX receiving the return value.
 * ============================================================
 */

#define SYSCALL_VECTOR      0x80

/*
 * Syscall Numbers
 */
#define SYS_DEBUG_WRITE     1ULL
#define SYS_IPC_SEND        2ULL
#define SYS_IPC_RECV        3ULL
#define SYS_EXIT            4ULL

/*
 * Syscall Return / Error Codes
 */
#define SYSCALL_SUCCESS      0LL
#define SYSCALL_EFAULT     (-14LL)  /* Invalid user memory buffer/address */
#define SYSCALL_EBUSY      (-16LL)  /* Resource or endpoint busy */
#define SYSCALL_EINVAL     (-22LL)  /* Invalid parameter / length / endpoint */
#define SYSCALL_ENOSYS     (-38LL)  /* Syscall not implemented */
#define SYSCALL_ECONNRESET (-104LL) /* Connection reset by peer / partner exit */


/*
 * ============================================================
 * Kernel Prototypes
 * ============================================================
 */

/*
 * Validate user buffer in the given address space (CR3 PML4 physical).
 *
 * Checks:
 *   1. Address is canonical
 *   2. Length does not overflow (no integer wrap-around)
 *   3. Range lies strictly within user address space (lower-half)
 *   4. Every page in the range is PRESENT and USER-accessible
 *   5. If write != 0, every page is WRITABLE
 *
 * Returns:
 *   0 on success
 *   SYSCALL_EFAULT on invalid address, unmapped page, or permission mismatch
 *   SYSCALL_EINVAL on integer overflow or invalid length
 */
int syscall_validate_user_buffer(
    uint64_t pml4_physical,
    uint64_t user_ptr,
    uint64_t length,
    int write
);

/*
 * Syscall dispatcher invoked from IDT vector 0x80 ISR.
 *
 * Reads frame->rax for the syscall number, dispatches to the
 * appropriate kernel service, and places the result in frame->rax.
 *
 * Returns:
 *   { context = 0, cr3 = 0 } when continuing current thread.
 *   { target_context, target_cr3 } when a context switch is required
 *   (e.g. caller blocked in synchronous IPC rendezvous).
 */
scheduler_switch_t syscall_handler(
    cpu_context_t *frame
);

/*
 * Kernel service: SYS_DEBUG_WRITE
 *
 * Validates the user buffer and outputs string to serial console.
 *
 * Returns:
 *   0 on success
 *   Negative error code on failure
 */
int64_t sys_debug_write(
    uint64_t pml4_physical,
    uint64_t user_buffer,
    uint64_t length
);

/*
 * Kernel service: SYS_IPC_SEND
 *
 * Synchronous send: transfers message to waiting receiver or blocks.
 */
int64_t sys_ipc_send(
    uint64_t pml4_physical,
    uint64_t endpoint_id,
    uint64_t user_msg_ptr,
    cpu_context_t *frame
);

/*
 * Kernel service: SYS_IPC_RECV
 *
 * Synchronous receive: receives message from waiting sender or blocks.
 */
int64_t sys_ipc_recv(
    uint64_t pml4_physical,
    uint64_t endpoint_id,
    uint64_t user_buf_ptr,
    cpu_context_t *frame
);

/*
 * Kernel service: SYS_EXIT
 *
 * Terminate calling thread/process with exit status.
 */
int sys_process_exit(
    int64_t exit_code
);

#endif

