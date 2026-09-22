ENTRY(_start)

KERNEL_VMA  = 0xFFFFFFFF80000000;
KERNEL_PHYS = 0x00200000;

PHDRS
{
    /*
     * AP trampoline:
     * eseguito dagli AP in real mode/protected mode
     * prima del passaggio al kernel higher-half.
     */
    apboot PT_LOAD FLAGS(5);

    /*
     * Bootstrap Multiboot2 + codice necessario
     * per entrare nel long mode.
     */
    boot PT_LOAD FLAGS(5);

    /*
     * Kernel executable code.
     */
    text PT_LOAD FLAGS(5);

    /*
     * Read-only data.
     */
    rodata PT_LOAD FLAGS(4);

    /*
     * Writable data + BSS.
     */
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    /*
     * ============================================================
     * AP TRAMPOLINE
     * ============================================================
     *
     * Deve stare in memoria bassa perché il SIPI contiene
     * solamente il vettore della pagina fisica:
     *
     *     0x08 -> 0x8000
     *
     * Deve inoltre rimanere completamente dentro la pagina
     * iniziale prevista per il trampoline.
     */
    . = 0x00008000;

    ap_trampoline_start = .;

    .ap_trampoline ALIGN(4K) :
    {
        KEEP(*(.ap_trampoline))
    } :apboot

    ap_trampoline_end = .;

    /*
     * Il trampoline deve rimanere entro 0x8000 + 0x1000.
     * Se cresce oltre una pagina, il link deve fallire.
     */
    ASSERT(ap_trampoline_end <= 0x00009000,
           "ERROR: AP trampoline exceeds one 4 KiB page")

    /*
     * ============================================================
     * LOW BOOT AREA
     * ============================================================
     *
     * Multiboot2 header + bootstrap code/data.
     *
     * Manteniamo questa area separata dal kernel higher-half.
     */
    . = 0x00100000;

    kernel_boot_start = .;

    /*
     * ------------------------------------------------------------
     * Multiboot2 header
     * ------------------------------------------------------------
     *
     * Deve rimanere molto presto nel file per essere facilmente
     * individuabile dai bootloader Multiboot2.
     */
    .multiboot ALIGN(8) :
    {
        KEEP(*(.multiboot))
    } :boot

    /*
     * ------------------------------------------------------------
     * Bootstrap code
     * ------------------------------------------------------------
     */
    .text.boot ALIGN(4K) :
    {
        KEEP(*(.text.boot))
    } :boot

    /*
     * ------------------------------------------------------------
     * Bootstrap read-only data
     * ------------------------------------------------------------
     */
    .rodata.boot ALIGN(4K) :
    {
        KEEP(*(.rodata.boot))
    } :boot

    /*
     * ------------------------------------------------------------
     * Bootstrap BSS
     * ------------------------------------------------------------
     *
     * Contiene:
     * - PML4
     * - page tables iniziali
     * - bootstrap stack
     * - AP stack
     * - Multiboot state
     */
    .bss.boot ALIGN(4K) :
    {
        KEEP(*(.bss.boot))
    } :boot

    kernel_boot_end = .;

    /*
     * ============================================================
     * HIGHER-HALF KERNEL
     * ============================================================
     *
     * Virtual address:
     *
     *     0xFFFFFFFF80000000
     *
     * Physical address:
     *
     *     0x00200000
     *
     * Il bootstrap prepara già la mappatura higher-half.
     */
    . = KERNEL_VMA;

    kernel_start = KERNEL_PHYS;

    /*
     * ------------------------------------------------------------
     * Executable kernel code
     * ------------------------------------------------------------
     */
    .text ALIGN(4K) :
        AT(KERNEL_PHYS)
    {
        *(.text)
        *(.text.*)
    } :text

    /*
     * ------------------------------------------------------------
     * Read-only data
     * ------------------------------------------------------------
     */
    .rodata ALIGN(4K) :
        AT(KERNEL_PHYS + (ADDR(.rodata) - KERNEL_VMA))
    {
        *(.rodata)
        *(.rodata.*)
    } :rodata

    /*
     * ------------------------------------------------------------
     * Writable initialized data
     * ------------------------------------------------------------
     */
    .data ALIGN(4K) :
        AT(KERNEL_PHYS + (ADDR(.data) - KERNEL_VMA))
    {
        *(.data)
        *(.data.*)
    } :data

    /*
     * ------------------------------------------------------------
     * Kernel BSS
     * ------------------------------------------------------------
     */
    .bss ALIGN(4K) :
        AT(KERNEL_PHYS + (ADDR(.bss) - KERNEL_VMA))
    {
        *(COMMON)
        *(.bss)
        *(.bss.*)
    } :data

    /*
     * Fine fisica del kernel.
     *
     * PMM usa kernel_end per riservare tutto il range:
     *
     *     [0, kernel_end)
     *
     * quindi anche il trampoline a 0x8000 e il bootstrap
     * stack risultano già protetti dal PMM.
     */
    kernel_end = LOADADDR(.bss) + SIZEOF(.bss);

    /*
     * ============================================================
     * DISCARDED SECTIONS
     * ============================================================
     */
    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note.GNU-stack)
    }
}