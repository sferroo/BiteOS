section .multiboot

align 8

header_start:

    dd 0xE85250D6
    dd 0
    dd header_end - header_start
    dd -(0xE85250D6 + 0 + (header_end - header_start))

    dw 0
    dw 0
    dd 8

header_end:


section .bss.boot nobits alloc noexec write

align 4096

p4_table:
    resb 4096

p3_table:
    resb 4096

p2_tables:
    resb 4096 * 4


; Higher-half PDPT

high_p3_table:
    resb 4096


; Higher-half page directories

high_p2_tables:
    resb 4096 * 2


; Bootstrap stack

align 16

stack_bottom:
    resb 16384

stack_top:


; Multiboot parameters

align 8

multiboot_magic:
    resq 1

multiboot_info:
    resq 1


section .rodata.boot

align 8

gdt64:

    dq 0

.code_offset:

    dq (1 << 44) | \
       (1 << 43) | \
       (1 << 41) | \
       (1 << 47) | \
       (1 << 53)

.pointer:

    dw $ - gdt64 - 1
    dq gdt64


section .text.boot

bits 32

global _start

extern kernel_main


_start:

    cli
    cld

    mov esp, stack_top


    ; ========================================================
    ; MULTIBOOT2 PARAMETERS
    ; ========================================================

    mov [multiboot_magic], eax
    mov [multiboot_info], ebx


    ; ========================================================
    ; IDENTITY MAP FIRST 4 GiB
    ; ========================================================

    mov eax, p3_table
    or eax, 0x03

    mov [p4_table], eax

    xor edi, edi


.map_p3:

    mov eax, p2_tables

    mov ecx, edi
    shl ecx, 12

    add eax, ecx

    or eax, 0x03

    mov [p3_table + edi * 8], eax


    xor ecx, ecx


.map_p2:

    mov eax, ecx
    shl eax, 21

    mov edx, edi
    shl edx, 30

    add eax, edx

    ; Present + Writable + 2 MiB page

    or eax, 0x83

    mov edx, p2_tables

    mov ebx, edi
    shl ebx, 12

    add edx, ebx

    mov [edx + ecx * 8], eax

    inc ecx

    cmp ecx, 512
    jne .map_p2

    inc edi

    cmp edi, 4
    jne .map_p3


    ; ========================================================
    ; HIGHER-HALF PML4
    ;
    ; FFFFFFFF80000000
    ;
    ; PML4 index = 511
    ; ========================================================

    mov eax, high_p3_table
    or eax, 0x03

    mov [p4_table + 511 * 8], eax


    ; ========================================================
    ; HIGHER-HALF PDPT
    ; ========================================================

    mov eax, high_p2_tables
    or eax, 0x03

    mov [high_p3_table + 510 * 8], eax


    mov eax, high_p2_tables
    add eax, 4096
    or eax, 0x03

    mov [high_p3_table + 511 * 8], eax


    ; ========================================================
    ; HIGHER-HALF PD #0
    ;
    ; IMPORTANT:
    ;
    ; Virtual:
    ;
    ; FFFFFFFF80000000
    ;
    ; Physical:
    ;
    ; 00200000
    ;
    ; Therefore every PDE gets +00200000.
    ; ========================================================

    xor ecx, ecx


.map_high_pd0:

    mov eax, ecx

    shl eax, 21

    add eax, 0x00200000

    or eax, 0x83

    mov edx, high_p2_tables

    mov [edx + ecx * 8], eax

    inc ecx

    cmp ecx, 512
    jne .map_high_pd0


    ; ========================================================
    ; HIGHER-HALF PD #1
    ;
    ; Maps:
    ;
    ; virtual FFFFFFFFC0000000
    ;
    ; physical 40000000 + 200000
    ; ========================================================

    xor ecx, ecx


.map_high_pd1:

    mov eax, ecx

    shl eax, 21

    add eax, 0x40200000

    or eax, 0x83

    mov edx, high_p2_tables

    add edx, 4096

    mov [edx + ecx * 8], eax

    inc ecx

    cmp ecx, 512
    jne .map_high_pd1


    ; ========================================================
    ; LOAD CR3
    ; ========================================================

    mov eax, p4_table
    mov cr3, eax


    ; ========================================================
    ; ENABLE PAE
    ; ========================================================

    mov eax, cr4

    or eax, (1 << 5)

    mov cr4, eax


    ; ========================================================
    ; ENABLE LONG MODE
    ; ========================================================

    mov ecx, 0xC0000080

    rdmsr

    ; LME enables long mode; NXE makes the VMM's NX stack mappings valid.
    or eax, (1 << 8) | (1 << 11)

    wrmsr


    ; ========================================================
    ; ENABLE PAGING
    ; ========================================================

    mov eax, cr0

    or eax, (1 << 31)

    mov cr0, eax


    ; ========================================================
    ; LOAD GDT
    ; ========================================================

    lgdt [gdt64.pointer]


    ; ========================================================
    ; ENTER LONG MODE
    ; ========================================================

    jmp 0x08:long_mode_start


bits 64

long_mode_start:

    ; ========================================================
    ; FLAT SEGMENTS
    ; ========================================================

    xor eax, eax

    mov ax, 0

    mov ss, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax


    ; ========================================================
    ; BOOTSTRAP STACK
    ; ========================================================

    mov rsp, stack_top


    ; ========================================================
    ; MULTIBOOT PARAMETERS
    ; ========================================================

    mov rdi, [multiboot_magic]

    mov rsi, [multiboot_info]


    ; ========================================================
    ; ENTER HIGHER-HALF KERNEL
    ; ========================================================

    mov rax, kernel_main

    call rax


.hang:

    cli

    hlt

    jmp .hang


section .note.GNU-stack noalloc noexec nowrite progbits
