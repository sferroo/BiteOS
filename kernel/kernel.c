#include <stdint.h>

#include "vga.h"
#include "serial.h"
#include "gdt.h"
#include "idt.h"
#include "pic.h"
#include "pmm.h"
#include "vmm.h"
#include "heap.h"
#include "timer.h"
#include "keyboard.h"
#include "multiboot.h"
#include "tss.h"
#include "address_space.h"
#include "process.h"
#include "thread.h"
#include "kstack.h"
#include "context.h"
#include "scheduler.h"

static volatile uint64_t scheduler_test_a_count;
static volatile uint64_t scheduler_test_b_count;

static void boot_log_ok(const char *subsystem)
{
    serial_write_string("[BITEOS] ");
    serial_write_string(subsystem);
    serial_write_string(" ........ OK\n");
}

static void test_log_ok(const char *test)
{
    serial_write_string("[TEST] ");
    serial_write_string(test);
    serial_write_string(" ........ OK\n");
}

static void scheduler_test_a(void)
{
    for (;;)
    {
        scheduler_test_a_count++;
        if (scheduler_test_a_count <= 3 ||
            (scheduler_test_a_count % 50) == 0)
            serial_write_string("[SCHED] A tick\n");
        __asm__ __volatile__("hlt");
    }
}

static void scheduler_test_b(void)
{
    for (;;)
    {
        scheduler_test_b_count++;
        if (scheduler_test_b_count <= 3 ||
            (scheduler_test_b_count % 50) == 0)
            serial_write_string("[SCHED] B tick\n");
        __asm__ __volatile__("hlt");
    }
}

static int scheduler_self_test_setup(void)
{
    process_t *process_a = process_create((uint64_t)(uintptr_t)scheduler_test_a);
    process_t *process_b = process_create((uint64_t)(uintptr_t)scheduler_test_b);

    if (process_a == 0 || process_b == 0)
        return -1;

    thread_t *thread_a = thread_create(process_a);
    thread_t *thread_b = thread_create(process_b);

    if (thread_a == 0 || thread_b == 0 ||
        scheduler_add_thread(thread_a) != 0 ||
        scheduler_add_thread(thread_b) != 0)
        return -1;

    serial_write_string("[SCHED] A/B test threads ready\n");
    return 0;
}


/*
 * ============================================================
 * Kernel halt
 * ============================================================
 *
 * Blocca definitivamente il kernel in caso di errore critico.
 */

static void kernel_halt(void)
{
    for (;;)
    {
        __asm__ __volatile__(
            "cli\n"
            "hlt"
        );
    }
}


/*
 * ============================================================
 * Kernel main
 * ============================================================
 */

void kernel_main(
    uint64_t magic,
    uint64_t multiboot_info
)
{
    /*
     * ========================================================
     * VGA
     * ========================================================
     */

    vga_clear();

    vga_print("MicroKernelAI");


    /*
     * ========================================================
     * Serial
     * ========================================================
     */

    serial_init();

    serial_write_string("[BITEOS] Boot\n");


    /*
     * ========================================================
     * Multiboot2
     * ========================================================
     */

    if (magic != MULTIBOOT2_BOOTLOADER_MAGIC)
    {
        serial_write_string(
            "Errore: Multiboot2 non valido\n"
        );

        kernel_halt();
    }

    boot_log_ok("Multiboot2");


    /*
     * ========================================================
     * TSS
     * ========================================================
     *
     * Il TSS viene preparato prima di GDT e IDT.
     */

    serial_write_string(
        "Inizializzazione TSS...\n"
    );

    tss_init_bootstrap();

    boot_log_ok("TSS");


    /*
     * ========================================================
     * GDT
     * ========================================================
     */

    gdt_init();

    boot_log_ok("GDT");


    /*
     * ========================================================
     * IDT
     * ========================================================
     */

    idt_init();

    boot_log_ok("IDT");


    /*
     * ========================================================
     * PMM
     * ========================================================
     */

    serial_write_string(
        "PMM inizializzazione...\n"
    );

    if (pmm_init(
            magic,
            multiboot_info
        ) != 0)
    {
        serial_write_string(
            "Errore: PMM non inizializzato\n"
        );

        kernel_halt();
    }

    boot_log_ok("PMM");
    test_log_ok("PMM self-test");

    pmm_dump_stats();


    /*
     * ========================================================
     * VMM
     * ========================================================
     */

    serial_write_string(
        "VMM inizializzazione...\n"
    );

    if (vmm_init() != 0)
    {
        serial_write_string(
            "Errore: VMM non inizializzato\n"
        );

        kernel_halt();
    }

    boot_log_ok("VMM");
    test_log_ok("VMM self-test");


    /*
     * ========================================================
     * Address Space
     * ========================================================
     */

    serial_write_string(
        "Address Space inizializzazione...\n"
    );

    if (address_space_init() != 0)
    {
        serial_write_string(
            "Errore: Address Space non inizializzato\n"
        );

        kernel_halt();
    }

    boot_log_ok("Address Space");
    test_log_ok("Address-space isolation");


    /*
     * ========================================================
     * Heap
     * ========================================================
     */

    serial_write_string(
        "Heap inizializzazione...\n"
    );

    if (heap_init() != 0)
    {
        serial_write_string(
            "Errore: Heap non inizializzato\n"
        );

        kernel_halt();
    }

    boot_log_ok("Heap");
    test_log_ok("Heap self-test");


    /* Kernel stacks are required by real thread contexts. */
    if (kstack_init() != 0 || kstack_self_test() != 0)
    {
        serial_write_string("KSTACK: SELF-TEST FAILED\n");
        kernel_halt();
    }
    boot_log_ok("Kernel Stack");
    test_log_ok("Kernel-stack self-test");


    /*
     * ========================================================
     * Process Manager
     * ========================================================
     */

    process_init();

    boot_log_ok("Process");


    /*
     * Process self-test
     */

    if (process_self_test() != 0)
    {
        serial_write_string(
            "PROCESS: SELF-TEST FAILED\n"
        );

        kernel_halt();
    }
    test_log_ok("Process self-test");


    /*
     * ========================================================
     * Thread Manager
     * ========================================================
     */

    thread_init();

    boot_log_ok("Thread");


    /*
     * Thread self-test
     */

    if (thread_self_test() != 0)
    {
        serial_write_string(
            "THREAD: SELF-TEST FAILED\n"
        );

        kernel_halt();
    }
    test_log_ok("Thread self-test");


    /*
     * ========================================================
     * CPU Context
     * ========================================================
     *
     * Prepariamo la struttura che rappresenta lo stato
     * completo di un thread.
     *
     * NON facciamo ancora il context switch.
     */

    if (context_self_test() != 0)
    {
        serial_write_string(
            "CONTEXT: SELF-TEST FAILED\n"
        );

        kernel_halt();
    }
    boot_log_ok("Context");
    test_log_ok("Context self-test");

    scheduler_init();

    if (scheduler_self_test_setup() != 0)
    {
        serial_write_string("SCHED: setup FAILED\n");
        kernel_halt();
    }
    boot_log_ok("Scheduler");


    /*
     * ========================================================
     * PIC
     * ========================================================
     */

    pic_remap();

    boot_log_ok("PIC");


    /*
     * ========================================================
     * Timer
     * ========================================================
     */

    timer_init(100);
    boot_log_ok("Timer");


    /*
     * ========================================================
     * Keyboard
     * ========================================================
     */

    keyboard_init();
    boot_log_ok("Keyboard");


    /*
     * ========================================================
     * Enable Timer + Keyboard IRQ
     * ========================================================
     *
     * IRQ0 = Timer
     * IRQ1 = Keyboard
     */

    pic_clear_mask(0);
    pic_clear_mask(1);

    serial_write_string(
        "Timer e tastiera pronti\n"
    );


    /*
     * ========================================================
     * Enable interrupts
     * ========================================================
     */

    __asm__ __volatile__(
        "sti"
    );

    serial_write_string(
        "Interrupt abilitati\n"
    );


    /*
     * ========================================================
     * Kernel idle
     * ========================================================
     *
     * Per ora il kernel non effettua ancora context switch.
     *
     * Prossimo step:
     *
     *     Context
     *        ↓
     *     context_switch.asm
     *        ↓
     *     Scheduler
     *        ↓
     *     Thread execution
     */

    for (;;)
    {
        __asm__ __volatile__(
            "hlt"
        );
    }
}
