bits 64
global idt_flush
idt_flush:
    lidt [rdi]
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
