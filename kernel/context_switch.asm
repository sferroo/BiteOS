BITS 64

global context_switch_from_irq
extern scheduler_reap_zombie

context_switch_from_irq:
    mov rsp, rdi
    mov cr3, rdx

    mov r12, rdi
    and rsp, -16
    call scheduler_reap_zombie
    mov rsp, r12

    pop rax
    pop rbx
    pop rcx
    pop rdx
    pop rsi
    pop rdi
    pop rbp
    pop r8
    pop r9
    pop r10
    pop r11
    pop r12
    pop r13
    pop r14
    pop r15

    cmp qword [rsp], 0
    je .fresh_kernel_thread

    add rsp, 16
    iretq

.fresh_kernel_thread:
    mov rdx, [rsp + 16]
    mov rax, [rsp + 32]
    add rsp, 40
    sub rsp, 8
    push rax
    popfq
    jmp rdx

section .note.GNU-stack noalloc noexec nowrite progbits