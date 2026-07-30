#include <stdint.h>

#include "vga.h"
#include "serial.h"
#include "gdt.h"
#include "idt.h"
#include "pic.h"
#include "pmm.h"


void kernel_main(uint64_t magic, uint64_t multiboot_info)
{
    vga_clear();
    vga_print("MicroKernelAI");


    serial_init();

    serial_write_string("MicroKernelAI booting...\n");


    // Controllo Multiboot2

    if (magic != 0x36d76289)
    {
        serial_write_string("Errore: Multiboot2 non valido\n");

        while(1)
        {
            __asm__ __volatile__("hlt");
        }
    }
    else
    {
        serial_write_string("Multiboot2 OK\n");
    }


    // PMM (per ora solo preparazione)

    serial_write_string("PMM inizializzazione...\n");


    gdt_init();
    serial_write_string("GDT caricata\n");


    idt_init();
    serial_write_string("IDT caricata\n");


    pic_remap();
    serial_write_string("PIC rimappato\n");


    __asm__ __volatile__("sti");

    serial_write_string("Interrupt abilitati\n");


    while(1)
    {
        __asm__ __volatile__("hlt");
    }
}