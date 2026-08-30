ENTRY(_start)

/*
 * ============================================================
 * MicroKernelAI - Higher Half Kernel
 * ============================================================
 *
 * Bootstrap:
 *
 *     physical = virtual
 *     0x00100000+
 *
 * Kernel:
 *
 *     physical = 0x00200000+
 *     virtual  = 0xFFFFFFFF80000000+
 *
 * ============================================================
 */

KERNEL_VMA  = 0xFFFFFFFF80000000;
KERNEL_PHYS = 0x00200000;


/*
 * ============================================================
 * Program headers
 * ============================================================
 */

PHDRS
{
    boot   PT_LOAD FLAGS(5);
    text   PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data   PT_LOAD FLAGS(6);
}


/*
 * ============================================================
 * Sections
 * ============================================================
 */

SECTIONS
{
    /*
     * ========================================================
     * BOOTSTRAP
     * ========================================================
     *
     * Everything here remains identity mapped.
     */

    . = 0x00100000;

    kernel_boot_start = .;


    /*
     * Multiboot2 header
     */

    .multiboot ALIGN(8) :
    {
        KEEP(*(.multiboot))
    } :boot


    /*
     * Bootstrap assembly
     */

    .text.boot ALIGN(4K) :
    {
        KEEP(*(.text.boot))
    } :boot


    /*
     * Bootstrap read-only data
     *
     * Contains the temporary GDT.
     */

    .rodata.boot ALIGN(4K) :
    {
        KEEP(*(.rodata.boot))
    } :boot


    /*
     * Bootstrap BSS
     *
     * Contains:
     *
     *   PML4
     *   PDPT
     *   Page directories
     *   Higher-half page tables
     *   Bootstrap stack
     */

    .bss.boot ALIGN(4K) :
    {
        KEEP(*(.bss.boot))
    } :boot


    kernel_boot_end = .;


    /*
     * ========================================================
     * HIGHER-HALF KERNEL
     * ========================================================
     */

    . = KERNEL_VMA;

    /*
     * Physical beginning of the kernel.
     *
     * PMM uses this symbol to reserve the kernel.
     */

    kernel_start = KERNEL_PHYS;


    /*
     * ========================================================
     * TEXT
     * ========================================================
     */

    .text ALIGN(4K) :
        AT(KERNEL_PHYS)
    {
        *(.text)
        *(.text.*)
    } :text


    /*
     * ========================================================
     * RODATA
     * ========================================================
     */

    .rodata ALIGN(4K) :
        AT(KERNEL_PHYS + (ADDR(.rodata) - KERNEL_VMA))
    {
        *(.rodata)
        *(.rodata.*)
    } :rodata


    /*
     * ========================================================
     * DATA
     * ========================================================
     */

    .data ALIGN(4K) :
        AT(KERNEL_PHYS + (ADDR(.data) - KERNEL_VMA))
    {
        *(.data)
        *(.data.*)
    } :data


    /*
     * ========================================================
     * BSS
     * ========================================================
     */

    .bss ALIGN(4K) :
        AT(KERNEL_PHYS + (ADDR(.bss) - KERNEL_VMA))
    {
        *(COMMON)
        *(.bss)
        *(.bss.*)
    } :data


    /*
     * Physical end of the kernel.
     */

    kernel_end =
        LOADADDR(.bss) + SIZEOF(.bss);


    /*
     * ========================================================
     * Discard
     * ========================================================
     */

    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note.GNU-stack)
    }
}
