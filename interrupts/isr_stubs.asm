bits 64

%macro ISR_NOERRCODE 1
global isr%1
isr%1:
    push qword 0        ; error code fittizio, per uniformare lo stack frame
    push qword %1        ; numero dell'eccezione
    jmp isr_common_stub
%endmacro

%macro ISR_ERRCODE 1
global isr%1
isr%1:
    push qword %1        ; la CPU ha già pushato l'error code reale
    jmp isr_common_stub
%endmacro

%macro IRQ 2
global irq%1
irq%1:
    push qword 0
    push qword %2
    jmp irq_common_stub
%endmacro

ISR_NOERRCODE 0
ISR_NOERRCODE 1
ISR_NOERRCODE 2
ISR_NOERRCODE 3
ISR_NOERRCODE 4
ISR_NOERRCODE 5
ISR_NOERRCODE 6
ISR_NOERRCODE 7
ISR_ERRCODE   8
ISR_NOERRCODE 9
ISR_ERRCODE   10
ISR_ERRCODE   11
ISR_ERRCODE   12
ISR_ERRCODE   13
ISR_ERRCODE   14
ISR_NOERRCODE 15
ISR_NOERRCODE 16
ISR_ERRCODE   17
ISR_NOERRCODE 18
ISR_NOERRCODE 19
ISR_NOERRCODE 20
ISR_ERRCODE   21
ISR_NOERRCODE 22
ISR_NOERRCODE 23
ISR_NOERRCODE 24
ISR_NOERRCODE 25
ISR_NOERRCODE 26
ISR_NOERRCODE 27
ISR_NOERRCODE 28
ISR_NOERRCODE 29
ISR_NOERRCODE 30
ISR_NOERRCODE 31

IRQ 0, 32
IRQ 1, 33
IRQ 2, 34
IRQ 3, 35
IRQ 4, 36
IRQ 5, 37
IRQ 6, 38
IRQ 7, 39
IRQ 8, 40
IRQ 9, 41
IRQ 10, 42
IRQ 11, 43
IRQ 12, 44
IRQ 13, 45
IRQ 14, 46
IRQ 15, 47

extern isr_handler
extern irq_handler
extern context_switch_from_irq

%macro PUSHALL 0
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
%endmacro

%macro POPALL 0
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
%endmacro

isr_common_stub:
    PUSHALL
    cld
    mov rdi, rsp          ; frame pre-allineamento, stabile per il dispatcher C
    mov r12, rsp          ; r12 e' gia' preservato nel frame; il C ABI lo conserva
    and rsp, -16          ; SysV AMD64: rsp deve essere allineato prima di call
    call isr_handler
    mov rsp, r12
    POPALL
    add rsp, 16            ; rimuove int_no + err_code dallo stack
    iretq

irq_common_stub:
    PUSHALL
    cld
    mov rdi, rsp
    mov r12, rsp
    and rsp, -16
    call irq_handler
    test rax, rax
    jz .resume_current
    mov rdi, rax
    jmp context_switch_from_irq
.resume_current:
    mov rsp, r12
    POPALL
    add rsp, 16
    iretq

section .note.GNU-stack noalloc noexec nowrite progbits
