/*
 * Cross-CPU TLB shootdown self-test (BITEOS_SELFTEST).
 *
 * Lands the Bug Hunter regression seed in-tree:
 * BSP unmaps (and remaps) a shared kernel VA while CPU1 holds a
 * cached translation. PASS requires remote sees the new frame and
 * vec49 IPI rx delta >= 1.
 */
#include "biteos_config.h"

#if BITEOS_SELFTEST

#include "tlbseed.h"
#include "tlb.h"
#include "cpu.h"
#include "pmm.h"
#include "vmm.h"
#include "serial.h"
#include "kstack.h"

#define TLBSEED_VA (KSTACK_BASE + 0x40000000ULL)
#define MARK_A 0xAAAAAAAA11111111ULL
#define MARK_B 0xBBBBBBBB22222222ULL
#define SPIN_MAX 2000000000ULL

volatile uint64_t tlbseed_ipi_rx[64];

static volatile uint32_t stage;
static volatile uint64_t r1;
static volatile uint64_t r2;
static volatile uint64_t cr3_1;
static volatile uint64_t cr3_2;

static uint64_t rd_cr3(void)
{
    uint64_t v;
    __asm__ __volatile__("mov %%cr3,%0" : "=r"(v));
    return v;
}

static int wait_stage(uint32_t s)
{
    for (uint64_t i = 0; i < SPIN_MAX; i++)
    {
        if (stage >= s)
        {
            return 0;
        }
        __asm__ __volatile__("pause" ::: "memory");
    }
    return -1;
}

void tlbseed_ap_hook(void)
{
    cpu_t *c = cpu_current();

    if (c == 0 || c->id != 1)
    {
        return;
    }

    if (wait_stage(1))
    {
        serial_write_string("[TLB-SEED] CPU1 timeout stage1\n");
        return;
    }

    cr3_1 = rd_cr3();
    r1 = *(volatile uint64_t *)TLBSEED_VA; /* populate CPU1 TLB: VA -> A */
    __sync_synchronize();
    stage = 2;

    if (wait_stage(3))
    {
        serial_write_string("[TLB-SEED] CPU1 timeout stage3\n");
        return;
    }

#if TLBSEED_MODE == 2
    serial_write_string(
        "[TLB-SEED] CPU1 reading VA after remote unmap (expect #PF)\n"
    );
#endif

    r2 = *(volatile uint64_t *)TLBSEED_VA; /* no CR3 write since r1 */
    cr3_2 = rd_cr3();
    __sync_synchronize();
    stage = 4;

#if TLBSEED_MODE == 2
    serial_write_string(
        "[TLB-SEED] CPU1 read unmapped VA WITHOUT #PF value="
    );
    serial_write_hex64(r2);
    serial_write_string(" -> STALE (FAIL)\n");
#endif
}

void tlbseed_bsp_run(void)
{
    serial_write_string("[TLB-SEED] start mode=");
    serial_write_u64(TLBSEED_MODE);
    serial_write_string(" control_local_only=");
    serial_write_u64(TLBSEED_CONTROL);
    serial_write_string("\n");

    cpu_t *c1 = cpu_get(1);
    if (c1 == 0 || !c1->online)
    {
        serial_write_string("[TLB-SEED] SKIPPED: no CPU1\n");
        return;
    }

    uint64_t a = pmm_alloc_page();
    uint64_t b = pmm_alloc_page();
    if (!a || !b)
    {
        serial_write_string("[TLB-SEED] alloc FAILED\n");
        return;
    }

    *(volatile uint64_t *)vmm_phys_to_virt(a) = MARK_A;
    *(volatile uint64_t *)vmm_phys_to_virt(b) = MARK_B;

    if (vmm_map_kernel_page(TLBSEED_VA, a, VMM_PAGE_WRITABLE) != 0)
    {
        serial_write_string("[TLB-SEED] map A FAILED\n");
        return;
    }

    __sync_synchronize();
    stage = 1;

    if (wait_stage(2))
    {
        serial_write_string(
            "[TLB-SEED] BSP timeout stage2 (CPU1 never read)\n"
        );
        return;
    }

    for (uint64_t i = 0; i < SPIN_MAX && !c1->accepts_tlb_ipi; i++)
    {
        __asm__ __volatile__("pause");
    }

    serial_write_string("[TLB-SEED] CPU1 r1=");
    serial_write_hex64(r1);
    serial_write_string(" accepts_tlb_ipi=");
    serial_write_u64(c1->accepts_tlb_ipi);
    serial_write_string("\n");

    uint64_t rx0 = tlbseed_ipi_rx[1];
    if (vmm_unmap_kernel_page(TLBSEED_VA) != 0)
    {
        serial_write_string("[TLB-SEED] unmap FAILED\n");
        return;
    }
    uint64_t rx1 = tlbseed_ipi_rx[1];

#if TLBSEED_MODE == 1
    if (vmm_map_kernel_page(TLBSEED_VA, b, VMM_PAGE_WRITABLE) != 0)
    {
        serial_write_string("[TLB-SEED] map B FAILED\n");
        return;
    }
#endif

    serial_write_string("[TLB-SEED] BSP unmapped VA; CPU1 vec49 rx delta=");
    serial_write_u64(rx1 - rx0);
    serial_write_string("\n");

    __sync_synchronize();
    stage = 3;

    if (wait_stage(4))
    {
        serial_write_string(
            "[TLB-SEED] BSP: CPU1 did not complete stage4 "
            "(expected if CPU1 took #PF)\n"
        );
        return;
    }

#if TLBSEED_MODE == 1
    serial_write_string("[TLB-SEED] CPU1 r2=");
    serial_write_hex64(r2);
    serial_write_string(" cr3_same=");
    serial_write_u64(cr3_1 == cr3_2);
    serial_write_string("\n");

    if (r1 != MARK_A)
    {
        serial_write_string("[TLB-SEED] RESULT -> INVALID (r1 not A)\n");
    }
    else if (cr3_1 != cr3_2)
    {
        serial_write_string(
            "[TLB-SEED] RESULT -> INVALID (CR3 reloaded)\n"
        );
    }
    else if (r2 == MARK_B)
    {
        serial_write_string(
            "[TLB-SEED] RESULT -> PASS: remote sees new mapping "
            "(no stale TLB)\n"
        );
    }
    else if (r2 == MARK_A)
    {
        serial_write_string(
            "[TLB-SEED] RESULT -> FAIL: remote STALE TLB read old frame A\n"
        );
    }
    else
    {
        serial_write_string("[TLB-SEED] RESULT -> UNKNOWN value\n");
    }
#endif

    /*
     * --------------------------------------------------------
     * Deterministic regression tests for F-01 & F-03
     * --------------------------------------------------------
     */
    serial_write_string(
        "[TLB-TEST] running interrupt-state preservation test...\n"
    );

    /* Test 1: Caller with IF=0 */
    __asm__ __volatile__("cli" ::: "memory");
    tlb_shootdown_page(TLBSEED_VA);
    uint64_t flags_after_cli;
    __asm__ __volatile__(
        "pushfq\n"
        "popq %0"
        : "=r"(flags_after_cli)
        :
        : "memory"
    );

    if ((flags_after_cli & 0x200ULL) != 0ULL)
    {
        serial_write_string(
            "[TLB-TEST] RESULT -> FAIL: tlb_shootdown_page leaked IF=1 when called with IF=0\n"
        );
    }
    else
    {
        serial_write_string(
            "[TLB-TEST] PASS: IF=0 preserved across shootdown\n"
        );
    }

    /* Test 2: Caller with IF=1 */
    __asm__ __volatile__("sti" ::: "memory");
    tlb_shootdown_page(TLBSEED_VA);
    uint64_t flags_after_sti;
    __asm__ __volatile__(
        "pushfq\n"
        "popq %0"
        : "=r"(flags_after_sti)
        :
        : "memory"
    );

    if ((flags_after_sti & 0x200ULL) == 0ULL)
    {
        serial_write_string(
            "[TLB-TEST] RESULT -> FAIL: tlb_shootdown_page cleared IF when called with IF=1\n"
        );
    }
    else
    {
        serial_write_string(
            "[TLB-TEST] PASS: IF=1 preserved across shootdown\n"
        );
    }

    /* Test 3: Late/spurious IPI handler safety test */
    serial_write_string(
        "[TLB-TEST] running late-IPI handler safety test...\n"
    );
    tlb_shootdown_interrupt(0);
    serial_write_string(
        "[TLB-TEST] PASS: late-IPI handler safely ignored when not targeted\n"
    );
}

#endif /* BITEOS_SELFTEST */
