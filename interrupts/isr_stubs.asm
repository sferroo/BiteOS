BITS 64

; ============================================================
; BiteOS - Interrupt / IRQ stubs
; ============================================================

; ============================================================
; CPU exceptions - no CPU error code
; ============================================================

%macro ISR_NOERRCODE 1

global isr%1

isr%1:
    push qword 0
    push qword %1
    jmp isr_common_stub

%endmacro


; ============================================================
; CPU exceptions - CPU supplied error code
; ============================================================

%macro ISR_ERRCODE 1

global isr%1

isr%1:
    push qword %1
    jmp isr_common_stub

%endmacro


; ============================================================
; Legacy PIC IRQ
; ============================================================

%macro IRQ 2

global irq%1

irq%1:
    push qword 0
    push qword %2
    jmp irq_common_stub

%endmacro


; ============================================================
; CPU exceptions
; ============================================================

ISR_NOERRCODE 0
ISR_NOERRCODE 1
ISR_NOERRCODE 2
ISR_NOERRCODE 3
ISR_NOERRCODE 4
ISR_NOERRCODE 5
ISR_NOERRCODE 6
ISR_NOERRCODE 7
ISR_ERRCODE 8
ISR_NOERRCODE 9
ISR_ERRCODE 10
ISR_ERRCODE 11
ISR_ERRCODE 12
ISR_ERRCODE 13
ISR_ERRCODE 14
ISR_NOERRCODE 15
ISR_NOERRCODE 16
ISR_ERRCODE 17
ISR_NOERRCODE 18
ISR_NOERRCODE 19
ISR_NOERRCODE 20
ISR_ERRCODE 21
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


; ============================================================
; Legacy PIC IRQs
; IRQ0 -> 32
; IRQ1 -> 33
; ...
; IRQ15 -> 47
; ============================================================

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


; ============================================================
; Local APIC Timer
; Vector 48 / 0x30
; ============================================================

global lapic_timer_irq

lapic_timer_irq:
    ; Hardware IRQs do not push an error code.
    ; Create the same prefix expected by cpu_context_t.
    push qword 0
    push qword 48
    jmp lapic_timer_common_stub


; ============================================================
; TLB shootdown IPI
; Vector 49 / 0x31
; ============================================================

global tlb_shootdown_irq

tlb_shootdown_irq:
    push qword 0
    push qword 49
    jmp tlb_shootdown_common_stub


; ============================================================
; Reschedule IPI
; Vector 50 / 0x32
; ============================================================

global reschedule_irq

reschedule_irq:
    push qword 0
    push qword 50
    jmp reschedule_common_stub


; ============================================================
; External functions
; ============================================================

extern isr_handler
extern irq_handler
extern lapic_timer_handler
extern tlb_shootdown_interrupt
extern scheduler_tick
extern reschedule_irq_handler
extern scheduler_reschedule_eval
extern context_switch_from_irq


; ============================================================
; PUSHALL
;
; cpu_context_t register order:
;
; RAX
; RBX
; RCX
; RDX
; RSI
; RDI
; RBP
; R8
; R9
; R10
; R11
; R12
; R13
; R14
; R15
; ============================================================

%macro PUSHALL 0
    push r15
    push r14
    push r13
    push r12
    push r11
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rcx
    push rbx
    push rax
%endmacro


; ============================================================
; POPALL
; ============================================================

%macro POPALL 0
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
%endmacro


; ============================================================
; CPU exception dispatcher
; ============================================================

isr_common_stub:
    PUSHALL
    cld

    ; RDI = cpu_context_t
    mov rdi, rsp

    ; Preserve original frame.
    mov r12, rsp

    ; Align stack for SysV AMD64.
    and rsp, -16
    call isr_handler

    ; Restore original frame.
    mov rsp, r12

    POPALL

    ; Remove vector + error_code.
    add rsp, 16
    iretq


; ============================================================
; Legacy PIC IRQ dispatcher
; ============================================================

irq_common_stub:
    PUSHALL
    cld

    ; RDI = current cpu_context_t
    mov rdi, rsp

    ; Preserve original frame.
    mov r12, rsp

    ; Align stack for SysV AMD64.
    and rsp, -16
    call irq_handler

    ; RAX == 0:
    ; Continue current thread.
    test rax, rax
    jz .resume_current

    ; RAX = replacement cpu_context_t.
    ; RDX = target CR3.
    mov rdi, rax
    jmp context_switch_from_irq

.resume_current:
    ; Restore original frame.
    mov rsp, r12

    POPALL

    ; Remove vector + error_code.
    add rsp, 16
    iretq


; ============================================================
; Local APIC Timer dispatcher
; ============================================================

lapic_timer_common_stub:
    PUSHALL
    cld

    ; RDI = cpu_context_t
    mov rdi, rsp

    ; Preserve original frame.
    mov r12, rsp

    ; Align stack for SysV AMD64.
    and rsp, -16

    ; LAPIC timer accounting / EOI.
    call lapic_timer_handler

    ; Restore original frame before scheduler_tick().
    mov rsp, r12

    ; RDI = original interrupt context.
    mov rdi, r12

    ;
    ; scheduler_tick() returns scheduler_switch_t by value:
    ;
    ;     RAX = target context
    ;     RDX = target CR3
    ;
    ; A zero RAX means that the current context continues.
    ;


    call scheduler_tick

    ; No switch requested.
    test rax, rax
    jz .lapic_resume_current

    ; RAX = replacement cpu_context_t.
    ; RDX = target CR3.
    mov rdi, rax
    jmp context_switch_from_irq

.lapic_resume_current:
    ; Restore original frame.
    mov rsp, r12

    POPALL

    ; Remove vector + error_code.
    add rsp, 16
    iretq


; ============================================================
; TLB shootdown dispatcher
; ============================================================
;
; No context switch. INVLPG + ACK + EOI only.
;

tlb_shootdown_common_stub:
    PUSHALL
    cld

    mov rdi, rsp
    mov r12, rsp
    and rsp, -16
    call tlb_shootdown_interrupt

    mov rsp, r12
    POPALL
    add rsp, 16
    iretq


; ============================================================
; Reschedule IPI dispatcher
; ============================================================

reschedule_common_stub:
    PUSHALL
    cld

    ; RDI = cpu_context_t
    mov rdi, rsp

    ; Preserve original frame
    mov r12, rsp

    ; Align stack for SysV AMD64
    and rsp, -16

    ; EOI to local APIC and record IPI reception
    call reschedule_irq_handler

    ; Restore original frame before evaluating switch
    mov rsp, r12
    mov rdi, r12

    ; Check if context switch is needed
    call scheduler_reschedule_eval

    test rax, rax
    jz .resched_resume_current

    ; RAX = replacement cpu_context_t, RDX = target CR3
    mov rdi, rax
    jmp context_switch_from_irq

.resched_resume_current:
    mov rsp, r12
    POPALL
    add rsp, 16
    iretq


; ============================================================
; BiteOS Syscall Stub (Vector 128 / 0x80)
; ============================================================

extern syscall_handler
global isr128

isr128:
    push qword 0
    push qword 128
    jmp syscall_common_stub

syscall_common_stub:
    PUSHALL
    cld

    ; RDI = cpu_context_t *
    mov rdi, rsp

    ; Preserve original frame.
    mov r12, rsp

    ; Align stack for SysV AMD64.
    and rsp, -16
    call syscall_handler

    ; RAX = target context, RDX = target CR3
    ; Zero RAX indicates current thread continues.
    test rax, rax
    jz .syscall_resume_current

    ; Context switch requested (e.g. caller blocked in IPC)
    ; RDI = target context, RDX = target CR3
    mov rdi, rax
    jmp context_switch_from_irq

.syscall_resume_current:
    ; Restore original frame.
    mov rsp, r12

    POPALL

    ; Remove vector + error_code.
    add rsp, 16
    iretq


; ============================================================
; GNU stack metadata
; ============================================================

section .note.GNU-stack noalloc noexec nowrite progbits

