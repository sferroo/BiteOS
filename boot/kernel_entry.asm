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


; ============================================================
; BOOTSTRAP DATA
; ============================================================

section .bss.boot nobits alloc noexec write

align 4096

; ============================================================
; BOOTSTRAP PML4
; ============================================================

global p4_table

p4_table:
    resb 4096


; ============================================================
; IDENTITY-MAPPED PDPT
; ============================================================

p3_table:
    resb 4096


; ============================================================
; IDENTITY-MAPPED PAGE DIRECTORIES
;
; 4 * 512 * 2 MiB = 4 GiB
; ============================================================

p2_tables:
    resb 4096 * 4


; ============================================================
; HIGHER-HALF PDPT
; ============================================================

high_p3_table:
    resb 4096


; ============================================================
; HIGHER-HALF PAGE DIRECTORIES
; ============================================================

high_p2_tables:
    resb 4096 * 2


; ============================================================
; BSP BOOTSTRAP STACK
; ============================================================

align 16

stack_bottom:
    resb 16384

stack_top:


; ============================================================
; AP BOOTSTRAP STACK
; ============================================================
;
; Temporary stack used while an AP transitions from:
;
; real mode
;     ↓
; protected mode
;     ↓
; long mode
;     ↓
; C
;
; Later SMP initialization will replace this with a
; dedicated per-CPU stack.
;
; ============================================================

align 16

ap_stack_bottom:
    resb 16384

global ap_stack_top

ap_stack_top:


; ============================================================
; MULTIBOOT PARAMETERS
; ============================================================

align 8

multiboot_magic:
    resq 1

multiboot_info:
    resq 1


; ============================================================
; BOOTSTRAP GDT
; ============================================================

section .rodata.boot

align 8

global gdt64

gdt64:

    ; ========================================================
    ; 0x00 - NULL DESCRIPTOR
    ; ========================================================

    dq 0


    ; ========================================================
    ; 0x08 - 64-BIT KERNEL CODE
    ;
    ; P   = 1
    ; S   = 1
    ; Type= executable/readable
    ; L   = 1
    ;
    ; Base = 0
    ; Limit is ignored in 64-bit code mode.
    ; ========================================================

.code_offset:

    dq (1 << 44) | \
       (1 << 43) | \
       (1 << 41) | \
       (1 << 47) | \
       (1 << 53)


    ; ========================================================
    ; 0x10 - KERNEL DATA
    ;
    ; Flat writable data segment.
    ;
    ; Required by the AP trampoline while entering
    ; protected/long mode.
    ; ========================================================

.data_offset:

    dq 0x00CF92000000FFFF


; ============================================================
; GDT POINTER
; ============================================================

.pointer:

    dw $ - gdt64 - 1
    dq gdt64


; ============================================================
; BSP BOOTSTRAP CODE
; ============================================================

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
    ; VALIDATE BOOT HANDOFF AND REQUIRED CPU FEATURES
    ; ========================================================
    ; This entry path requires Multiboot2, PAE, 2 MiB pages,
    ; long mode, and NX. Check them before touching EFER or
    ; enabling paging so unsupported CPUs stop deterministically.

    cmp dword [multiboot_magic], 0x36D76289
    jne boot_unsupported

    ; Check that the EFLAGS.ID bit can be changed before CPUID.
    pushfd
    pop eax
    mov ecx, eax
    xor eax, (1 << 21)
    push eax
    popfd
    pushfd
    pop eax
    push ecx
    popfd
    xor eax, ecx
    test eax, (1 << 21)
    jz boot_unsupported

    ; PAE is required for long mode; PSE is required by the
    ; bootstrap's 2 MiB page mappings.
    mov eax, 1
    cpuid
    test edx, (1 << 6)
    jz boot_unsupported
    test edx, (1 << 3)
    jz boot_unsupported

    ; Extended leaf 0x80000001 reports long-mode and NX support.
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb boot_unsupported

    mov eax, 0x80000001
    cpuid
    test edx, (1 << 29)
    jz boot_unsupported
    test edx, (1 << 20)
    jz boot_unsupported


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
    ; Virtual:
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
    ; Virtual:
    ;
    ; FFFFFFFF80000000
    ;
    ; Physical:
    ;
    ; 00200000
    ;
    ; Each PDE maps a 2 MiB page.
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
    ; Virtual:
    ;
    ; FFFFFFFFC0000000
    ;
    ; Physical:
    ;
    ; 40200000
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

    ; LME = Long Mode Enable
    ; NXE = No-Execute Enable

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


; Unsupported CPU or invalid Multiboot2 handoff.
; Interrupts remain disabled; early bootstrap has no initialized console.
boot_unsupported:
    cli
.boot_unsupported_loop:
    hlt
    jmp .boot_unsupported_loop


; ============================================================
; 64-BIT BSP
; ============================================================

bits 64

long_mode_start:

    ; ========================================================
    ; FLAT SEGMENTS
    ; ========================================================
    ;
    ; Long mode does not use the base/limit of normal
    ; data segments, so NULL is sufficient here.
    ;
    ; The AP trampoline will use 0x10 during its protected
    ; mode transition.
    ; ========================================================

    xor eax, eax

    mov ax, 0

    mov ss, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax


    ; ========================================================
    ; BSP BOOTSTRAP STACK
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


; ============================================================
; BSP SHOULD NEVER RETURN FROM kernel_main
; ============================================================

.hang:

    cli

    hlt

    jmp .hang


; ============================================================
; GNU STACK NOTE
; ============================================================

section .note.GNU-stack noalloc noexec nowrite progbits
