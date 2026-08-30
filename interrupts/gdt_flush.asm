bits 64

global gdt_flush

gdt_flush:

    ; RDI = pointer to GDT descriptor

    lgdt [rdi]

    ; Reload kernel data segments

    mov ax, 0x10

    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Reload CS

    push qword 0x08

    lea rax, [rel .reload_cs]

    push rax

    retfq

.reload_cs:

    ret


section .note.GNU-stack noalloc noexec nowrite progbits