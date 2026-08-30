bits 64

global context_switch_from_irq

%define CONTEXT_SIZE 160

; RDI points to cpu_context_t. The layout is exactly the PUSHALL frame:
; r15..rax, vector, error_code, RIP, CS and RFLAGS.  This routine changes
; RSP to the selected thread stack, restores every GPR and exits with IRETQ.
context_switch_from_irq:
    mov rsp, rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    cmp qword [rsp], 0
    je .start_kernel_thread
    add rsp, 16
    iretq

; Fresh kernel contexts have no hardware IRQ frame.  They use vector zero as
; a marker and start with a normal kernel RSP instead of IRETQ.
.start_kernel_thread:
    mov rdx, [rsp + 16]
    push qword [rsp + 32]
    add rsp, 40
    popfq
    jmp rdx

section .note.GNU-stack noalloc noexec nowrite progbits
