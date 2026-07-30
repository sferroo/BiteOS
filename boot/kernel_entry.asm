section .multiboot
align 8

header_start:
    dd 0xE85250D6                ; Magic Multiboot2
    dd 0                         ; Architecture i386
    dd header_end - header_start ; Header length
    dd -(0xE85250D6 + 0 + (header_end - header_start))

    ; End tag
    dw 0
    dw 0
    dd 8

header_end:


section .bss

align 4096

p4_table:
    resb 4096

p3_table:
    resb 4096

p2_table:
    resb 4096


; Stack kernel 16 KB

align 16

stack_bottom:
    resb 16384

stack_top:


; Salvataggio parametri Multiboot2

align 8

multiboot_magic:
    resq 1

multiboot_info:
    resq 1



section .rodata

align 8

gdt64:

    dq 0

.code_offset:
    dq (1<<44) | (1<<43) | (1<<41) | (1<<47) | (1<<53)


.pointer:
    dw $ - gdt64 - 1
    dq gdt64



section .text

bits 32

global _start
extern kernel_main


_start:

    cli

    mov esp, stack_top


    ; ===================================
    ; Salviamo parametri Multiboot2
    ;
    ; EAX = magic
    ; EBX = info address
    ; ===================================

    mov [multiboot_magic], eax
    mov [multiboot_info], ebx



    ; ===================================
    ; Identity mapping primo 1GB
    ; pagine da 2MB
    ; ===================================


    mov eax, p3_table
    or eax, 0b11
    mov [p4_table], eax


    mov eax, p2_table
    or eax, 0b11
    mov [p3_table], eax



    xor ecx, ecx


.map_p2:

    mov eax, 0x200000

    mul ecx

    or eax, 0b10000011

    mov [p2_table + ecx*8], eax


    inc ecx

    cmp ecx, 512

    jne .map_p2



    ; ===================================
    ; Carica paging
    ; ===================================

    mov eax, p4_table

    mov cr3, eax



    ; Abilita PAE

    mov eax, cr4

    or eax, 1 << 5

    mov cr4, eax



    ; Abilita Long Mode

    mov ecx, 0xC0000080

    rdmsr

    or eax, 1 << 8

    wrmsr



    ; Attiva paging

    mov eax, cr0

    or eax, 1 << 31

    mov cr0, eax



    ; Carica GDT 64 bit

    lgdt [gdt64.pointer]



    ; Salto in long mode

    jmp 0x08:long_mode_start





bits 64


long_mode_start:


    ; segmenti flat

    mov ax,0

    mov ss,ax
    mov ds,ax
    mov es,ax
    mov fs,ax
    mov gs,ax



    mov rsp, stack_top



    ; ===================================
    ; Recuperiamo parametri Multiboot2
    ;
    ; RDI = primo argomento C
    ; RSI = secondo argomento C
    ; ===================================


    mov rdi, [multiboot_magic]

    mov rsi, [multiboot_info]



    call kernel_main



.hang:

    hlt

    jmp .hang
