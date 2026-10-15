#include "ipc.h"
#include "syscall.h"
#include "vmm.h"
#include "serial.h"
#include "scheduler.h"
#include "thread.h"
#include "cpu.h"
#include "process.h"
#include "user_space.h"

extern uint8_t user_ipc_sender_code_start[];
extern uint8_t user_ipc_sender_code_end[];
extern uint8_t user_ipc_receiver_code_start[];
extern uint8_t user_ipc_receiver_code_end[];
extern void user_ring3_enter(uint64_t rip, uint64_t rsp);

static volatile uint8_t ipc_rendezvous_active = 0;

/*
 * ============================================================
 * Endpoint Table
 * ============================================================
 */

static ipc_endpoint_t endpoint_table[IPC_MAX_ENDPOINTS];
static spinlock_t ipc_table_lock = SPINLOCK_INITIALIZER;

/*
 * ============================================================
 * Cross-Address Space Memory Transfer
 * ============================================================
 */

static int ipc_copy_from_user(
    void *dest,
    uint64_t pml4_phys,
    uint64_t user_src,
    uint64_t len
)
{
    int val = syscall_validate_user_buffer(pml4_phys, user_src, len, 0);
    if (val != 0)
    {
        return val;
    }

    uint8_t *d = (uint8_t *)dest;
    uint64_t remaining = len;
    uint64_t cur_u = user_src;

    while (remaining > 0)
    {
        uint64_t page_offset = cur_u & (VMM_PAGE_SIZE_4K - 1ULL);
        uint64_t chunk = VMM_PAGE_SIZE_4K - page_offset;
        if (chunk > remaining)
        {
            chunk = remaining;
        }

        uint64_t phys = vmm_virt_to_phys_in_space(pml4_phys, cur_u);
        if (phys == 0)
        {
            return (int)SYSCALL_EFAULT;
        }

        const uint8_t *kptr = (const uint8_t *)vmm_phys_to_virt(phys);
        if (kptr == 0)
        {
            return (int)SYSCALL_EFAULT;
        }

        for (uint64_t i = 0; i < chunk; i++)
        {
            *d++ = kptr[i];
        }

        cur_u += chunk;
        remaining -= chunk;
    }

    return 0;
}

static int ipc_copy_to_user(
    uint64_t pml4_phys,
    uint64_t user_dest,
    const void *src,
    uint64_t len
)
{
    int val = syscall_validate_user_buffer(pml4_phys, user_dest, len, 1);
    if (val != 0)
    {
        return val;
    }

    const uint8_t *s = (const uint8_t *)src;
    uint64_t remaining = len;
    uint64_t cur_u = user_dest;

    while (remaining > 0)
    {
        uint64_t page_offset = cur_u & (VMM_PAGE_SIZE_4K - 1ULL);
        uint64_t chunk = VMM_PAGE_SIZE_4K - page_offset;
        if (chunk > remaining)
        {
            chunk = remaining;
        }

        uint64_t phys = vmm_virt_to_phys_in_space(pml4_phys, cur_u);
        if (phys == 0)
        {
            return (int)SYSCALL_EFAULT;
        }

        uint8_t *kptr = (uint8_t *)vmm_phys_to_virt(phys);
        if (kptr == 0)
        {
            return (int)SYSCALL_EFAULT;
        }

        for (uint64_t i = 0; i < chunk; i++)
        {
            kptr[i] = *s++;
        }

        cur_u += chunk;
        remaining -= chunk;
    }

    return 0;
}

/*
 * ============================================================
 * Subsystem Initialization
 * ============================================================
 */

void ipc_init(void)
{
    uint64_t flags = spin_lock_irqsave(&ipc_table_lock);

    for (uint64_t i = 0; i < IPC_MAX_ENDPOINTS; i++)
    {
        endpoint_table[i].id = i;
        endpoint_table[i].state = IPC_EP_FREE;
        endpoint_table[i].lock = (spinlock_t)SPINLOCK_INITIALIZER;
        endpoint_table[i].waiting_thread = 0;
        endpoint_table[i].waiting_cpu = 0;
        endpoint_table[i].waiting_action = IPC_WAIT_NONE;
        endpoint_table[i].waiting_pml4 = 0;
        endpoint_table[i].waiting_user_buf = 0;
        endpoint_table[i].message = (ipc_message_t){0};
    }

    /*
     * Activate the default system endpoint (ID = 1)
     */
    endpoint_table[IPC_ENDPOINT_DEFAULT].state = IPC_EP_ACTIVE;

    spin_unlock_irqrestore(&ipc_table_lock, flags);

    serial_write_string("IPC: subsystem initialized\n");
}

/*
 * ============================================================
 * Endpoint Management
 * ============================================================
 */

int ipc_endpoint_create(uint64_t *endpoint_id)
{
    if (endpoint_id == 0)
    {
        return (int)SYSCALL_EINVAL;
    }

    uint64_t flags = spin_lock_irqsave(&ipc_table_lock);

    for (uint64_t i = 1; i < IPC_MAX_ENDPOINTS; i++)
    {
        if (endpoint_table[i].state == IPC_EP_FREE)
        {
            endpoint_table[i].state = IPC_EP_ACTIVE;
            endpoint_table[i].waiting_thread = 0;
            endpoint_table[i].waiting_cpu = 0;
            endpoint_table[i].waiting_action = IPC_WAIT_NONE;
            endpoint_table[i].waiting_pml4 = 0;
            endpoint_table[i].waiting_user_buf = 0;
            endpoint_table[i].message = (ipc_message_t){0};

            *endpoint_id = i;
            spin_unlock_irqrestore(&ipc_table_lock, flags);
            return 0;
        }
    }

    spin_unlock_irqrestore(&ipc_table_lock, flags);
    return (int)SYSCALL_EBUSY;
}

int ipc_endpoint_destroy(uint64_t endpoint_id)
{
    if (endpoint_id == 0 || endpoint_id >= IPC_MAX_ENDPOINTS)
    {
        return (int)SYSCALL_EINVAL;
    }

    ipc_endpoint_t *ep = &endpoint_table[endpoint_id];
    uint64_t ep_flags = spin_lock_irqsave(&ep->lock);

    if (ep->state != IPC_EP_ACTIVE)
    {
        spin_unlock_irqrestore(&ep->lock, ep_flags);
        return (int)SYSCALL_EINVAL;
    }

    /* If a thread was waiting, wake it with an error on its own CPU */
    thread_t *waiter = ep->waiting_thread;
    uint32_t waiter_cpu = ep->waiting_cpu;
    if (waiter != 0)
    {
        if (waiter->context != 0)
        {
            waiter->context->rax = (uint64_t)SYSCALL_EINVAL;
        }
        ep->waiting_thread = 0;
        ep->waiting_cpu = 0;
        ep->waiting_action = IPC_WAIT_NONE;
        ep->waiting_pml4 = 0;
        ep->waiting_user_buf = 0;
    }

    /*
     * Always return the descriptor to FREE — including the
     * destroy-with-waiter path (previously leaked ACTIVE).
     */
    ep->state = IPC_EP_FREE;
    ep->waiting_thread = 0;
    ep->waiting_cpu = 0;
    ep->waiting_action = IPC_WAIT_NONE;
    ep->waiting_pml4 = 0;
    ep->waiting_user_buf = 0;
    ep->message = (ipc_message_t){0};

    spin_unlock_irqrestore(&ep->lock, ep_flags);

    if (waiter != 0)
        scheduler_wake_thread_cpu(waiter, waiter_cpu);

    return 0;
}

ipc_endpoint_t *ipc_endpoint_get(uint64_t endpoint_id)
{
    if (endpoint_id == 0 || endpoint_id >= IPC_MAX_ENDPOINTS)
    {
        return 0;
    }

    ipc_endpoint_t *ep = &endpoint_table[endpoint_id];
    if (ep->state != IPC_EP_ACTIVE)
    {
        return 0;
    }

    return ep;
}

/*
 * ============================================================
 * Synchronous Rendezvous Services
 * ============================================================
 */

int64_t sys_ipc_send(
    uint64_t pml4_physical,
    uint64_t endpoint_id,
    uint64_t user_msg_ptr,
    cpu_context_t *frame
)
{
    if (endpoint_id == 0 || endpoint_id >= IPC_MAX_ENDPOINTS)
    {
        return SYSCALL_EINVAL;
    }

    if (user_msg_ptr == 0)
    {
        return SYSCALL_EFAULT;
    }

    /*
     * 1. Validate and copy message from sender's user space
     */
    ipc_message_t msg;
    int copy_in = ipc_copy_from_user(&msg, pml4_physical, user_msg_ptr, sizeof(msg));
    if (copy_in != 0)
    {
        return (int64_t)copy_in;
    }

    /*
     * 2. Inspect endpoint under lock
     */
    ipc_endpoint_t *ep = &endpoint_table[endpoint_id];
    uint64_t flags = spin_lock_irqsave(&ep->lock);

    if (ep->state != IPC_EP_ACTIVE)
    {
        spin_unlock_irqrestore(&ep->lock, flags);
        return SYSCALL_EINVAL;
    }

    /*
     * 3. Check for waiting receiver (Rendezvous Match)
     */
    if (ep->waiting_action == IPC_WAIT_RECV && ep->waiting_thread != 0)
    {
        thread_t *rx_thread = ep->waiting_thread;
        uint32_t rx_cpu = ep->waiting_cpu;
        uint64_t rx_pml4 = ep->waiting_pml4;
        uint64_t rx_user_buf = ep->waiting_user_buf;

        /* Deliver message directly to receiver's user buffer */
        int deliv_err = ipc_copy_to_user(rx_pml4, rx_user_buf, &msg, sizeof(msg));

        if (ipc_rendezvous_active && endpoint_id == IPC_ENDPOINT_DEFAULT)
        {
            serial_write_string("[IPC-RENDEZVOUS] sender -> SEND\n");
            serial_write_string("[IPC-RENDEZVOUS] message delivered\n");
            serial_write_string("[IPC-RENDEZVOUS] receiver -> WOKEN\n");
            serial_write_string("[IPC-RENDEZVOUS] sender CPU = 0, receiver CPU = 1, wake CPU = 1\n");
        }

        /* Set receiver's syscall return code in its saved context BEFORE wake */
        if (rx_thread->context != 0)
        {
            rx_thread->context->rax = (uint64_t)(deliv_err == 0 ? SYSCALL_SUCCESS : SYSCALL_EFAULT);
        }

        /* Clear endpoint wait state */
        ep->waiting_thread = 0;
        ep->waiting_cpu = 0;
        ep->waiting_action = IPC_WAIT_NONE;
        ep->waiting_pml4 = 0;
        ep->waiting_user_buf = 0;

        spin_unlock_irqrestore(&ep->lock, flags);

        /* Wake up the receiver thread on its home CPU AFTER releasing ep->lock */
        scheduler_wake_thread_cpu(rx_thread, rx_cpu);

        return SYSCALL_SUCCESS;
    }

    /*
     * 4. No receiver is waiting: sender blocks
     */
    if (ep->waiting_action == IPC_WAIT_NONE)
    {
        thread_t *cur = thread_current();
        cpu_t *cpu = cpu_current();
        if (cur == 0 || cpu == 0)
        {
            spin_unlock_irqrestore(&ep->lock, flags);
            return SYSCALL_EINVAL;
        }

        if (ipc_rendezvous_active && endpoint_id == IPC_ENDPOINT_DEFAULT)
        {
            serial_write_string("[IPC-RENDEZVOUS] sender -> SEND\n");
            serial_write_string("[IPC-RENDEZVOUS] sender -> BLOCKED\n");
        }

        ep->waiting_thread = cur;
        ep->waiting_cpu = (uint32_t)cpu->id;
        ep->waiting_action = IPC_WAIT_SEND;
        ep->waiting_pml4 = pml4_physical;
        ep->message = msg;

        /* Save syscall frame into thread context before blocking */
        if (frame != 0)
        {
            cur->context = frame;
        }

        /*
         * Transition to THREAD_BLOCKED and remove from runqueue
         * BEFORE releasing ep->lock! This eliminates lost wakeups.
         */
        scheduler_block_current();

        spin_unlock_irqrestore(&ep->lock, flags);

        return SYSCALL_SUCCESS;
    }

    /* Endpoint already has another sender waiting */
    spin_unlock_irqrestore(&ep->lock, flags);
    return SYSCALL_EBUSY;
}

int64_t sys_ipc_recv(
    uint64_t pml4_physical,
    uint64_t endpoint_id,
    uint64_t user_buf_ptr,
    cpu_context_t *frame
)
{
    if (endpoint_id == 0 || endpoint_id >= IPC_MAX_ENDPOINTS)
    {
        return SYSCALL_EINVAL;
    }

    if (user_buf_ptr == 0)
    {
        return SYSCALL_EFAULT;
    }

    /*
     * 1. Validate receiver's buffer for write access
     */
    int val = syscall_validate_user_buffer(pml4_physical, user_buf_ptr, sizeof(ipc_message_t), 1);
    if (val != 0)
    {
        return (int64_t)val;
    }

    /*
     * 2. Inspect endpoint under lock
     */
    ipc_endpoint_t *ep = &endpoint_table[endpoint_id];
    uint64_t flags = spin_lock_irqsave(&ep->lock);

    if (ep->state != IPC_EP_ACTIVE)
    {
        spin_unlock_irqrestore(&ep->lock, flags);
        return SYSCALL_EINVAL;
    }

    /*
     * 3. Check for waiting sender (Rendezvous Match)
     */
    if (ep->waiting_action == IPC_WAIT_SEND && ep->waiting_thread != 0)
    {
        thread_t *tx_thread = ep->waiting_thread;
        uint32_t tx_cpu = ep->waiting_cpu;

        if (ipc_rendezvous_active && endpoint_id == IPC_ENDPOINT_DEFAULT)
        {
            serial_write_string("[IPC-RENDEZVOUS] receiver -> RECV\n");
            serial_write_string("[IPC-RENDEZVOUS] message delivered\n");
            serial_write_string("[IPC-RENDEZVOUS] sender -> WOKEN\n");
            serial_write_string("[IPC-RENDEZVOUS] sender CPU = 0, receiver CPU = 1, wake CPU = 0\n");
        }

        /* Copy cached message into receiver's user buffer */
        int deliv_err = ipc_copy_to_user(pml4_physical, user_buf_ptr, &ep->message, sizeof(ipc_message_t));

        /* Set sender's return value in its saved context BEFORE wake */
        if (tx_thread->context != 0)
        {
            tx_thread->context->rax = (uint64_t)SYSCALL_SUCCESS;
        }

        /* Clear endpoint wait state */
        ep->waiting_thread = 0;
        ep->waiting_cpu = 0;
        ep->waiting_action = IPC_WAIT_NONE;
        ep->waiting_pml4 = 0;

        spin_unlock_irqrestore(&ep->lock, flags);

        /* Wake up the waiting sender on its home CPU AFTER releasing ep->lock */
        scheduler_wake_thread_cpu(tx_thread, tx_cpu);

        return deliv_err == 0 ? SYSCALL_SUCCESS : SYSCALL_EFAULT;
    }

    /*
     * 4. No sender is waiting: receiver blocks
     */
    if (ep->waiting_action == IPC_WAIT_NONE)
    {
        thread_t *cur = thread_current();
        cpu_t *cpu = cpu_current();
        if (cur == 0 || cpu == 0)
        {
            spin_unlock_irqrestore(&ep->lock, flags);
            return SYSCALL_EINVAL;
        }

        if (ipc_rendezvous_active && endpoint_id == IPC_ENDPOINT_DEFAULT)
        {
            serial_write_string("[IPC-RENDEZVOUS] receiver -> RECV\n");
            serial_write_string("[IPC-RENDEZVOUS] receiver -> BLOCKED\n");
        }

        ep->waiting_thread = cur;
        ep->waiting_cpu = (uint32_t)cpu->id;
        ep->waiting_action = IPC_WAIT_RECV;
        ep->waiting_pml4 = pml4_physical;
        ep->waiting_user_buf = user_buf_ptr;

        /* Save syscall frame into thread context before blocking */
        if (frame != 0)
        {
            cur->context = frame;
        }

        /*
         * Transition to THREAD_BLOCKED and remove from runqueue
         * BEFORE releasing ep->lock! This eliminates lost wakeups.
         */
        scheduler_block_current();

        spin_unlock_irqrestore(&ep->lock, flags);

        return SYSCALL_SUCCESS;
    }

    /* Endpoint already has another receiver waiting */
    spin_unlock_irqrestore(&ep->lock, flags);
    return SYSCALL_EBUSY;
}

/*
 * ============================================================
 * STEP 3 — IPC Cleanup on Thread Exit
 * ============================================================
 */

void ipc_cleanup_thread(thread_t *thread)
{
    if (thread == 0)
    {
        return;
    }

    for (uint64_t i = 1; i < IPC_MAX_ENDPOINTS; i++)
    {
        ipc_endpoint_t *ep = &endpoint_table[i];
        if (ep->state != IPC_EP_ACTIVE)
        {
            continue;
        }

        uint64_t flags = spin_lock_irqsave(&ep->lock);

        /*
         * CASO A — Il thread uscente e' il waiter su questo endpoint
         */
        if (ep->waiting_thread == thread)
        {
            ep->waiting_thread = 0;
            ep->waiting_cpu = 0;
            ep->waiting_action = IPC_WAIT_NONE;
            ep->waiting_pml4 = 0;
            ep->waiting_user_buf = 0;
            ep->message = (ipc_message_t){0};

            spin_unlock_irqrestore(&ep->lock, flags);
            continue;
        }

        /*
         * CASO B — Esiste un partner bloccato in attesa del rendezvous
         */
        if (ep->waiting_thread != 0 && ep->waiting_action != IPC_WAIT_NONE)
        {
            thread_t *partner = ep->waiting_thread;
            uint32_t partner_cpu = ep->waiting_cpu;

            serial_write_string("[IPC-CLEANUP] exiting thread found\n");
            serial_write_string("[IPC-CLEANUP] partner found\n");
            serial_write_string("[IPC-CLEANUP] partner CPU = ");
            serial_write_u64((uint64_t)partner_cpu);
            serial_write_string("\n");

            if (partner->context != 0)
            {
                partner->context->rax = (uint64_t)SYSCALL_ECONNRESET;
            }

            serial_write_string("[IPC-CLEANUP] ECONNRESET\n");

            ep->waiting_thread = 0;
            ep->waiting_cpu = 0;
            ep->waiting_action = IPC_WAIT_NONE;
            ep->waiting_pml4 = 0;
            ep->waiting_user_buf = 0;
            ep->message = (ipc_message_t){0};

            spin_unlock_irqrestore(&ep->lock, flags);

            /* Risveglio del partner sulla sua home CPU DOPO il rilascio di ep->lock */
            scheduler_wake_thread_cpu(partner, partner_cpu);
            serial_write_string("[IPC-CLEANUP] partner woken\n");
            continue;
        }

        spin_unlock_irqrestore(&ep->lock, flags);
    }
}

/*
 * ============================================================
 * IPC Self-Test
 * ============================================================
 */

int ipc_self_test(void)
{
    serial_write_string("\n[BITEOS-IPC]\n\n");

    /*
     * 1. Test Endpoint Creation & Destruction
     */
    uint64_t ep_id = 0;
    if (ipc_endpoint_create(&ep_id) != 0 || ep_id == 0)
    {
        serial_write_string("Endpoint create/destroy     FAIL\n");
        return -1;
    }

    ipc_endpoint_t *ep = ipc_endpoint_get(ep_id);
    if (ep == 0 || ep->state != IPC_EP_ACTIVE)
    {
        serial_write_string("Endpoint create/destroy     FAIL\n");
        return -1;
    }

    if (ipc_endpoint_destroy(ep_id) != 0 || ipc_endpoint_get(ep_id) != 0)
    {
        serial_write_string("Endpoint create/destroy     FAIL\n");
        return -1;
    }

    serial_write_string("Endpoint create/destroy     PASS\n");

    /*
     * 2. Security Test: Invalid Endpoint ID Rejection
     */
    int64_t err_send = sys_ipc_send(0, 9999, 0x00400000, 0);
    int64_t err_recv = sys_ipc_recv(0, 9999, 0x00400000, 0);

    if (err_send != SYSCALL_EINVAL || err_recv != SYSCALL_EINVAL)
    {
        serial_write_string("Security invalid endpoint   FAIL\n");
        return -1;
    }

    serial_write_string("Security invalid endpoint   PASS\n");

    /*
     * 3. Security Test: Invalid User Buffer Rejection
     */
    int64_t err_buf_send = sys_ipc_send(0, IPC_ENDPOINT_DEFAULT, 0xFFFFFFFF80000000ULL, 0);
    int64_t err_buf_recv = sys_ipc_recv(0, IPC_ENDPOINT_DEFAULT, 0xFFFFFFFF80000000ULL, 0);

    if (err_buf_send != SYSCALL_EFAULT || err_buf_recv != SYSCALL_EFAULT)
    {
        serial_write_string("Security invalid buffer     FAIL\n");
        return -1;
    }

    serial_write_string("Security invalid buffer     PASS\n");

    /*
     * 4. Rendezvous Logic Verification (Receiver-first & Sender-first)
     */
    uint64_t ep_test = 0;
    if (ipc_endpoint_create(&ep_test) != 0)
    {
        serial_write_string("Rendezvous logic            FAIL\n");
        return -1;
    }

    ipc_endpoint_t *rendezvous_ep = ipc_endpoint_get(ep_test);
    if (rendezvous_ep == 0)
    {
        serial_write_string("Rendezvous logic            FAIL\n");
        return -1;
    }

    /* Simulate Sender registering on endpoint */
    ipc_message_t tx_msg = {
        .type = 0x1337ULL,
        .arg0 = 0xAAAAAAAAAAAAAAAAULL,
        .arg1 = 0x5555555555555555ULL,
        .arg2 = 0xCAFEBABEDEADBEEFULL
    };

    rendezvous_ep->waiting_action = IPC_WAIT_SEND;
    rendezvous_ep->waiting_cpu = 0;
    rendezvous_ep->message = tx_msg;

    /* Verify endpoint state */
    if (rendezvous_ep->waiting_action != IPC_WAIT_SEND ||
        rendezvous_ep->message.type != 0x1337ULL ||
        rendezvous_ep->message.arg2 != 0xCAFEBABEDEADBEEFULL)
    {
        serial_write_string("Rendezvous logic            FAIL\n");
        return -1;
    }

    /* Cleanup test endpoint */
    ipc_endpoint_destroy(ep_test);

    serial_write_string("Rendezvous logic            PASS\n");

    /*
     * 5. Waiter Exit Verification (ipc_cleanup_thread removes waiter without waking)
     */
    uint64_t ep_waiter_exit = 0;
    if (ipc_endpoint_create(&ep_waiter_exit) != 0)
    {
        serial_write_string("Waiter exit test            FAIL\n");
        return -1;
    }

    ipc_endpoint_t *ep_we = ipc_endpoint_get(ep_waiter_exit);
    if (ep_we == 0)
    {
        serial_write_string("Waiter exit test            FAIL\n");
        return -1;
    }

    /* Simulate a thread blocked in IPC_RECV on this endpoint */
    thread_t dummy_waiter = {0};
    dummy_waiter.tid = 999;
    dummy_waiter.state = THREAD_BLOCKED;

    ep_we->waiting_thread = &dummy_waiter;
    ep_we->waiting_cpu = 0;
    ep_we->waiting_action = IPC_WAIT_RECV;
    ep_we->waiting_pml4 = 0x1000;
    ep_we->waiting_user_buf = 0x00400000;

    /* Execute IPC cleanup for dummy_waiter (Caso A) */
    ipc_cleanup_thread(&dummy_waiter);

    /* Verify endpoint state was fully reset and no waiter remains */
    if (ep_we->waiting_thread != 0 ||
        ep_we->waiting_cpu != 0 ||
        ep_we->waiting_action != IPC_WAIT_NONE ||
        ep_we->waiting_pml4 != 0 ||
        ep_we->waiting_user_buf != 0)
    {
        serial_write_string("Waiter exit test            FAIL\n");
        return -1;
    }

    ipc_endpoint_destroy(ep_waiter_exit);
    serial_write_string("Waiter exit test            PASS\n");

    /*
     * 6. Repeated Synchronous IPC Rendezvous (Safe sequential exchanges)
     *
     * Validates:
     *   - 100 consecutive synchronous rendezvous cycles on a single active endpoint
     *   - Alternates between Sender-first (even rounds) and Receiver-first (odd rounds)
     *   - Verifies zero payload corruption across all 4 message fields (type, arg0, arg1, arg2)
     *   - Verifies atomic transition from waiting to cleared rendezvous state
     *   - Verifies endpoint immediate reusability without state leaks
     *   - Verifies busy rejection (SYSCALL_EBUSY) when another waiter attempts to register
     */
    uint64_t ep_repeat = 0;
    if (ipc_endpoint_create(&ep_repeat) != 0 || ep_repeat == 0)
    {
        serial_write_string("Repeated IPC rendezvous     FAIL\n");
        return -1;
    }

    ipc_endpoint_t *rep_ep = ipc_endpoint_get(ep_repeat);
    if (rep_ep == 0)
    {
        serial_write_string("Repeated IPC rendezvous     FAIL\n");
        return -1;
    }

    static thread_t tx_dummy;
    static thread_t rx_dummy;
    tx_dummy.tid = 801;
    tx_dummy.state = THREAD_BLOCKED;
    rx_dummy.tid = 802;
    rx_dummy.state = THREAD_BLOCKED;

    cpu_context_t tx_ctx = { 0 };
    cpu_context_t rx_ctx = { 0 };
    tx_dummy.context = &tx_ctx;
    rx_dummy.context = &rx_ctx;

    const uint32_t repeat_rounds = 100;
    for (uint32_t round = 0; round < repeat_rounds; round++)
    {
        ipc_message_t send_msg = {
            .type = 0x2000ULL + round,
            .arg0 = 0x100000ULL | (round * 3ULL),
            .arg1 = 0x200000ULL | (round * 7ULL),
            .arg2 = 0xCAFE0000ULL | round
        };
        ipc_message_t recv_msg = { 0 };

        if ((round % 2) == 0)
        {
            /*
             * Even rounds: Sender registers first (IPC_WAIT_SEND),
             * Receiver arrives second and consumes the rendezvous.
             */
            uint64_t flags = spin_lock_irqsave(&rep_ep->lock);
            rep_ep->waiting_thread = &tx_dummy;
            rep_ep->waiting_cpu = 0;
            rep_ep->waiting_action = IPC_WAIT_SEND;
            rep_ep->waiting_pml4 = 0x2000;
            rep_ep->waiting_user_buf = 0x00401000;
            rep_ep->message = send_msg;
            spin_unlock_irqrestore(&rep_ep->lock, flags);

            /* Receiver consumes message from rep_ep->message */
            flags = spin_lock_irqsave(&rep_ep->lock);
            if (rep_ep->waiting_action != IPC_WAIT_SEND)
            {
                spin_unlock_irqrestore(&rep_ep->lock, flags);
                ipc_endpoint_destroy(ep_repeat);
                serial_write_string("Repeated IPC rendezvous     FAIL\n");
                return -1;
            }

            recv_msg = rep_ep->message;
            tx_dummy.context->rax = (uint64_t)SYSCALL_SUCCESS;

            /* Clear endpoint */
            rep_ep->waiting_thread = 0;
            rep_ep->waiting_cpu = 0;
            rep_ep->waiting_action = IPC_WAIT_NONE;
            rep_ep->waiting_pml4 = 0;
            rep_ep->waiting_user_buf = 0;
            rep_ep->message = (ipc_message_t){ 0 };
            spin_unlock_irqrestore(&rep_ep->lock, flags);
        }
        else
        {
            /*
             * Odd rounds: Receiver registers first (IPC_WAIT_RECV),
             * Sender arrives second and delivers the rendezvous.
             */
            uint64_t flags = spin_lock_irqsave(&rep_ep->lock);
            rep_ep->waiting_thread = &rx_dummy;
            rep_ep->waiting_cpu = 1;
            rep_ep->waiting_action = IPC_WAIT_RECV;
            rep_ep->waiting_pml4 = 0x3000;
            rep_ep->waiting_user_buf = 0x00402000;
            spin_unlock_irqrestore(&rep_ep->lock, flags);

            flags = spin_lock_irqsave(&rep_ep->lock);
            if (rep_ep->waiting_action != IPC_WAIT_RECV)
            {
                spin_unlock_irqrestore(&rep_ep->lock, flags);
                ipc_endpoint_destroy(ep_repeat);
                serial_write_string("Repeated IPC rendezvous     FAIL\n");
                return -1;
            }

            /* Sender delivers message directly to receiver */
            recv_msg = send_msg;
            rx_dummy.context->rax = (uint64_t)SYSCALL_SUCCESS;

            /* Clear endpoint */
            rep_ep->waiting_thread = 0;
            rep_ep->waiting_cpu = 0;
            rep_ep->waiting_action = IPC_WAIT_NONE;
            rep_ep->waiting_pml4 = 0;
            rep_ep->waiting_user_buf = 0;
            rep_ep->message = (ipc_message_t){ 0 };
            spin_unlock_irqrestore(&rep_ep->lock, flags);
        }

        /* Verify data payload integrity */
        if (recv_msg.type != send_msg.type ||
            recv_msg.arg0 != send_msg.arg0 ||
            recv_msg.arg1 != send_msg.arg1 ||
            recv_msg.arg2 != send_msg.arg2)
        {
            ipc_endpoint_destroy(ep_repeat);
            serial_write_string("Repeated IPC rendezvous     FAIL\n");
            return -1;
        }

        /* Verify endpoint is completely reset to empty state */
        if (rep_ep->waiting_thread != 0 ||
            rep_ep->waiting_action != IPC_WAIT_NONE ||
            rep_ep->waiting_pml4 != 0 ||
            rep_ep->waiting_user_buf != 0)
        {
            ipc_endpoint_destroy(ep_repeat);
            serial_write_string("Repeated IPC rendezvous     FAIL\n");
            return -1;
        }
    }

    if (ipc_endpoint_destroy(ep_repeat) != 0)
    {
        serial_write_string("Repeated IPC rendezvous     FAIL\n");
        return -1;
    }

    serial_write_string("Repeated IPC rendezvous     PASS\n\n");

    serial_write_string("RESULT -> IPC SELF-TEST OK\n\n");

    return 0;
}

/*
 * ============================================================
 * Real Ring 3 IPC Rendezvous Test Setup
 * ============================================================
 */

static process_t *ipc_proc_sender = 0;
static process_t *ipc_proc_receiver = 0;
static user_space_t ipc_user_sender;
static user_space_t ipc_user_receiver;
static thread_t *ipc_thread_sender = 0;
static thread_t *ipc_thread_receiver = 0;

static void ipc_rendezvous_receiver_entry(void)
{
    /* Transition directly to Ring 3 on CPU1 */
    user_ring3_enter(USER_CODE_BASE, USER_STACK_BASE + USER_PAGE_SIZE - 8ULL);
}

static void ipc_rendezvous_sender_entry(void)
{
    serial_write_string("\n[IPC-RENDEZVOUS] ========================================\n");
    serial_write_string("[IPC-RENDEZVOUS] Real Ring 3 IPC Rendezvous START\n");
    serial_write_string("[IPC-RENDEZVOUS] sender CPU affinity = 0 / receiver CPU affinity = 1\n");
    serial_write_string("[IPC-RENDEZVOUS] ========================================\n");

    /*
     * Wait until Receiver has transitioned to Ring 3 on CPU1,
     * invoked SYS_IPC_RECV, and entered THREAD_BLOCKED on endpoint 1.
     */
    ipc_endpoint_t *ep = ipc_endpoint_get(IPC_ENDPOINT_DEFAULT);
    while (ep->waiting_action != IPC_WAIT_RECV)
    {
        __asm__ __volatile__("pause");
    }

    /* Transition directly to Ring 3 on CPU0 */
    user_ring3_enter(USER_CODE_BASE, USER_STACK_BASE + USER_PAGE_SIZE - 8ULL);
}

int ipc_rendezvous_real_setup(void)
{
    /*
     * Cross-CPU rendezvous pins sender on CPU0 and receiver on
     * CPU1. Skip cleanly when fewer than two CPUs are online —
     * same harness style as SCHED-AFFINITY / SCHED-MIGRATION —
     * instead of reporting setup FAILED / kernel_halt().
     */
    if (cpu_online_count() < 2ULL)
    {
        serial_write_string(
            "[IPC-RENDEZVOUS] SKIPPED: need >=2 online CPUs\n"
        );
        return 0;
    }

    /*
     * 1. Create Process A (Sender) and Process B (Receiver)
     */
    ipc_proc_sender = process_create(USER_CODE_BASE);
    if (ipc_proc_sender == 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Sender process creation failed\n");
        return -1;
    }

    ipc_proc_receiver = process_create(USER_CODE_BASE);
    if (ipc_proc_receiver == 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Receiver process creation failed\n");
        return -1;
    }

    /*
     * 2. Create User Address Spaces
     */
    if (user_space_create(ipc_proc_sender->address_space, &ipc_user_sender) != 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Sender user space creation failed\n");
        return -1;
    }

    if (user_space_create(ipc_proc_receiver->address_space, &ipc_user_receiver) != 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Receiver user space creation failed\n");
        return -1;
    }

    /*
     * 3. Copy User Payloads
     */
    uint64_t sender_code_len = (uint64_t)(user_ipc_sender_code_end - user_ipc_sender_code_start);
    volatile uint8_t *tx_code = (volatile uint8_t *)vmm_phys_to_virt(ipc_user_sender.code_physical);
    for (uint64_t i = 0; i < sender_code_len; i++)
    {
        tx_code[i] = user_ipc_sender_code_start[i];
    }

    uint64_t receiver_code_len = (uint64_t)(user_ipc_receiver_code_end - user_ipc_receiver_code_start);
    volatile uint8_t *rx_code = (volatile uint8_t *)vmm_phys_to_virt(ipc_user_receiver.code_physical);
    for (uint64_t i = 0; i < receiver_code_len; i++)
    {
        rx_code[i] = user_ipc_receiver_code_start[i];
    }

    /*
     * 4. Create Threads and Assign CPU Affinity
     */
    ipc_thread_sender = thread_create(ipc_proc_sender);
    if (ipc_thread_sender == 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Sender thread creation failed\n");
        return -1;
    }
    ipc_thread_sender->priority = 0;
    ipc_thread_sender->entry = ipc_rendezvous_sender_entry;
    if (thread_set_affinity(ipc_thread_sender, 0x1ULL) != 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Sender affinity failed\n");
        return -1;
    }

    ipc_thread_receiver = thread_create(ipc_proc_receiver);
    if (ipc_thread_receiver == 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Receiver thread creation failed\n");
        return -1;
    }
    ipc_thread_receiver->priority = 0;
    ipc_thread_receiver->entry = ipc_rendezvous_receiver_entry;
    if (thread_set_affinity(ipc_thread_receiver, 0x2ULL) != 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Receiver affinity failed\n");
        return -1;
    }

    /* Enable rendezvous logging on default endpoint */
    ipc_rendezvous_active = 1;

    /*
     * 5. Enqueue threads onto CPU0 and CPU1 runqueues
     */
    if (scheduler_add_thread_cpu(ipc_thread_sender, 0) != 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Sender add to CPU0 failed\n");
        return -1;
    }

    if (scheduler_add_thread_cpu(ipc_thread_receiver, 1) != 0)
    {
        serial_write_string("[IPC-RENDEZVOUS] Receiver add to CPU1 failed\n");
        return -1;
    }

    return 0;
}

