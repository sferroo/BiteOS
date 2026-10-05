#ifndef IPC_H
#define IPC_H

#include <stdint.h>
#include <stddef.h>

#include "spinlock.h"
#include "thread.h"

/*
 * ============================================================
 * BiteOS IPC Subsystem - Synchronous Rendezvous Architecture
 * ============================================================
 *
 * Microkernel Inter-Process Communication:
 *
 *   Sender                                Receiver
 *     |                                      |
 *     | sys_ipc_send(ep, msg)                | sys_ipc_recv(ep, buf)
 *     v                                      v
 *     +----------------- Kernel -------------+
 *     |              ipc_endpoint            |
 *     |                                      |
 *     | [Rendezvous: transfer data & wake]   |
 *     +--------------------------------------+
 *
 * Properties:
 *   - Synchronous rendezvous: sender and receiver must meet.
 *   - Zero dynamic buffer allocation: fixed 32-byte message.
 *   - Isolated memory: cross-address space copy via direct-map.
 * ============================================================
 */

#define IPC_MAX_ENDPOINTS      64ULL
#define IPC_ENDPOINT_DEFAULT    1ULL

/*
 * Fixed-size 32-byte IPC message (4 quadwords)
 */
typedef struct
{
    uint64_t type;
    uint64_t arg0;
    uint64_t arg1;
    uint64_t arg2;
} ipc_message_t;

/*
 * Endpoint States
 */
typedef enum
{
    IPC_EP_FREE   = 0,
    IPC_EP_ACTIVE = 1,
} ipc_endpoint_state_t;

/*
 * Wait Actions
 */
typedef enum
{
    IPC_WAIT_NONE = 0,
    IPC_WAIT_SEND = 1,
    IPC_WAIT_RECV = 2,
} ipc_wait_action_t;

/*
 * Synchronous Rendezvous Endpoint
 */
typedef struct
{
    uint64_t id;
    ipc_endpoint_state_t state;
    spinlock_t lock;

    /* Waiting partner in rendezvous */
    thread_t *waiting_thread;
    uint32_t waiting_cpu;
    ipc_wait_action_t waiting_action;

    /* Target address space (PML4 physical) of waiting thread */
    uint64_t waiting_pml4;

    /* User buffer virtual address of waiting thread */
    uint64_t waiting_user_buf;

    /* Cached message buffer during rendezvous */
    ipc_message_t message;

} ipc_endpoint_t;

/*
 * ============================================================
 * Kernel IPC API
 * ============================================================
 */

void ipc_init(void);

int ipc_endpoint_create(
    uint64_t *endpoint_id
);

int ipc_endpoint_destroy(
    uint64_t endpoint_id
);

ipc_endpoint_t *ipc_endpoint_get(
    uint64_t endpoint_id
);

int64_t sys_ipc_send(
    uint64_t pml4_physical,
    uint64_t endpoint_id,
    uint64_t user_msg_ptr,
    cpu_context_t *frame
);

int64_t sys_ipc_recv(
    uint64_t pml4_physical,
    uint64_t endpoint_id,
    uint64_t user_buf_ptr,
    cpu_context_t *frame
);

int ipc_self_test(void);

int ipc_rendezvous_real_setup(void);

void ipc_cleanup_thread(
    thread_t *thread
);

#endif
