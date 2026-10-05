bits 64

global user_entry
global user_enter_and_test
global user_test_code_start
global user_test_code_end
global test_saved_rsp
global test_recovery_rip
global run_with_kstack
global user_ring3_enter
global user_ipc_sender_code_start
global user_ipc_sender_code_end
global user_ipc_receiver_code_start
global user_ipc_receiver_code_end

section .text

user_entry:
.loop:
    jmp .loop


; ============================================================
; run_with_kstack
;
; int run_with_kstack(uint64_t new_rsp, int (*func)(void *), void *arg);
; SysV AMD64:
;   RDI = new_rsp
;   RSI = func
;   RDX = arg
; ============================================================
run_with_kstack:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15

    mov r11, rsp
    mov rsp, rdi
    push r11

    mov rdi, rdx
    call rsi

    pop rsp
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret



; ============================================================
; User test payload (executed in Ring 3 at 0x00400000)
; ============================================================
user_test_code_start:
    ; 1. Verifica CPL == 3 tramite segmento CS
    mov ax, cs
    and ax, 3
    cmp ax, 3
    jne .fail_test

    ; 2. Verifica scrittura su user stack (RSP punta a USER_STACK_BASE + 0x1000 - 8)
    mov rax, 0xCAFEBABE12345678
    mov [rsp], rax
    cmp [rsp], rax
    jne .fail_test

    ; 3. Scrive secondo valore sentinella sullo stack utente
    mov rax, 0x55AA55AA33333333
    mov [rsp - 8], rax
    cmp [rsp - 8], rax
    jne .fail_test

    ; 4. STEP 7: Valid SYS_DEBUG_WRITE syscall via int 0x80
    mov rax, 1                  ; SYS_DEBUG_WRITE
    lea rdi, [rel .user_message]
    mov rsi, .user_message_len
    int 0x80

    ; Salva esito della prima syscall sullo stack utente ([rsp - 16])
    mov [rsp - 16], rax
    cmp rax, 0
    jne .fail_test

    ; 5. STEP 8: Security Test 1 - Tentativo di passare puntatore kernel higher-half
    mov rax, 1                  ; SYS_DEBUG_WRITE
    mov rdi, 0xFFFFFFFF80000000 ; Higher-half kernel virtual address
    mov rsi, 32
    int 0x80

    ; Salva esito sullo stack utente ([rsp - 24]). Deve essere -14 (SYSCALL_EFAULT)
    mov [rsp - 24], rax
    cmp rax, -14
    jne .fail_test

    ; 6. STEP 8: Security Test 2 - Tentativo di passare puntatore lower-half non mappato
    mov rax, 1                  ; SYS_DEBUG_WRITE
    mov rdi, 0x0000000000500000 ; Unmapped lower-half user address
    mov rsi, 32
    int 0x80

    ; Salva esito sullo stack utente ([rsp - 32]). Deve essere -14 (SYSCALL_EFAULT)
    mov [rsp - 32], rax
    cmp rax, -14
    jne .fail_test

    ; 7. IPC Security Test 1: SYS_IPC_SEND con endpoint invalido (9999) -> RAX = -22 (-EINVAL)
    mov rax, 2                  ; SYS_IPC_SEND
    mov rdi, 9999               ; Endpoint non esistente
    lea rsi, [rel .user_message]
    int 0x80
    mov [rsp - 40], rax
    cmp rax, -22
    jne .fail_test

    ; 8. IPC Security Test 2: SYS_IPC_SEND con puntatore kernel -> RAX = -14 (-EFAULT)
    mov rax, 2                  ; SYS_IPC_SEND
    mov rdi, 1                  ; IPC_ENDPOINT_DEFAULT
    mov rsi, 0xFFFFFFFF80000000 ; Kernel pointer higher-half
    int 0x80
    mov [rsp - 48], rax
    cmp rax, -14
    jne .fail_test

    ; 9. IPC Security Test 3: SYS_IPC_RECV con puntatore kernel -> RAX = -14 (-EFAULT)
    mov rax, 3                  ; SYS_IPC_RECV
    mov rdi, 1                  ; IPC_ENDPOINT_DEFAULT
    mov rsi, 0xFFFFFFFF80000000 ; Kernel pointer higher-half
    int 0x80
    mov [rsp - 56], rax
    cmp rax, -14
    jne .fail_test

    ; 10. Test di isolamento: tentativo di accesso a memoria kernel higher-half
    ; In Ring 3 questa istruzione DEVE scatenare un Page Fault (#PF, vector 14)
    mov rdx, 0xFFFFFFFF80000000
    mov rax, [rdx]

    ; Se l'isolamento fallisse, loop di sicurezza
.fail_test:
    jmp .fail_test


.user_message:
    db "[BITEOS-USER] Hello from Ring 3 via syscall!", 10
.user_message_len equ $ - .user_message

user_test_code_end:



; ============================================================
; user_enter_and_test
;
; C prototype:
; int user_enter_and_test(uint64_t rip, uint64_t rsp);
; SysV AMD64:
;   RDI = rip (USER_CODE_BASE = 0x00400000)
;   RSI = rsp (USER_STACK_BASE + 0x1000 - 8)
; ============================================================
user_enter_and_test:
    ; Salva registri callee-saved per l'ABI C
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15

    ; Salva lo stack pointer corrente per il ritorno dal fault
    mov [rel test_saved_rsp], rsp

    ; Configura il punto di recovery
    lea rax, [rel .recovery_point]
    mov [rel test_recovery_rip], rax

    ; Carica i segmenti dati con il selettore Ring 3 (0x30 | 3 = 0x33)
    mov ax, 0x33
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    ; Costruisce il frame iretq per passare a CPL=3
    push qword 0x33            ; SS (User Data RPL 3)
    push rsi                   ; RSP (User stack)
    push qword 0x2             ; RFLAGS (bit 1 fisso a 1, IF disabilitato durante il micro-test)
    push qword 0x2B            ; CS (User Code RPL 3: 0x28 | 3)
    push rdi                   ; RIP (User entry point)

    iretq

.recovery_point:
    ; Tornati a Ring 0 dopo l'eccezione catturata
    ; Ripristina i segmenti dati kernel (0x10)
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    ; Ripristina registri callee-saved
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx

    xor eax, eax
    ret


; ============================================================
; user_ring3_enter
;
; void user_ring3_enter(uint64_t rip, uint64_t rsp);
; SysV AMD64:
;   RDI = rip (User entry point)
;   RSI = rsp (User stack pointer)
; ============================================================
user_ring3_enter:
    mov ax, 0x33
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push qword 0x33            ; SS (User Data RPL 3: 0x30 | 3)
    push rsi                   ; RSP (User stack)
    push qword 0x202           ; RFLAGS (IF=1, bit 1=1)
    push qword 0x2B            ; CS (User Code RPL 3: 0x28 | 3)
    push rdi                   ; RIP (User entry point)

    iretq


; ============================================================
; User IPC Receiver payload (executed in Ring 3 at 0x00400000)
; ============================================================
user_ipc_receiver_code_start:
    ; ---------------------------------------------------------
    ; PHASE 1: TEST A (Receiver blocks first)
    ; ---------------------------------------------------------
    ; 1. Clear receive buffer at [rsp - 64]
    mov qword [rsp - 64], 0
    mov qword [rsp - 56], 0
    mov qword [rsp - 48], 0
    mov qword [rsp - 40], 0

    ; 2. Call SYS_IPC_RECV (rax=3, rdi=1, rsi=rsp-64)
    ; Sender has not sent yet -> Receiver BLOCKS on CPU1!
    mov rax, 3
    mov rdi, 1
    lea rsi, [rsp - 64]
    int 0x80

    ; 3. Resumes here after Sender calls SYS_IPC_SEND and wakes Receiver!
    ; Save return RAX at [rsp - 16]
    mov [rsp - 16], rax

    ; 4. Verify message: type=1, arg0=0x1234, arg1=0x5678, arg2=0x9ABC, rax=0
    cmp rax, 0
    jne .rx_fail
    cmp qword [rsp - 64], 1
    jne .rx_fail
    cmp qword [rsp - 56], 0x1234
    jne .rx_fail
    cmp qword [rsp - 48], 0x5678
    jne .rx_fail
    cmp qword [rsp - 40], 0x9ABC
    jne .rx_fail

    ; Mark Test A passed at [rsp - 24]
    mov qword [rsp - 24], 0xCAFEBABE00000001

    ; Call SYS_DEBUG_WRITE to report MESSAGE VERIFIED
    mov rax, 1                  ; SYS_DEBUG_WRITE
    lea rdi, [rel .msg_rx_verified_a]
    mov rsi, .msg_rx_verified_a_len
    int 0x80

    ; ---------------------------------------------------------
    ; PHASE 2: TEST B (Sender blocks first, Receiver receives second)
    ; ---------------------------------------------------------
    ; Give Sender time to execute SYS_IPC_SEND and block on CPU0.
    mov rcx, 500000
.delay_spin_b:
    pause
    dec rcx
    jnz .delay_spin_b

    ; Clear receive buffer again
    mov qword [rsp - 64], 0
    mov qword [rsp - 56], 0
    mov qword [rsp - 48], 0
    mov qword [rsp - 40], 0

    ; Call SYS_IPC_RECV (rax=3, rdi=1, rsi=rsp-64)
    ; Sender is already waiting on endpoint -> Rendezvous match!
    ; Message delivered! Sender woken on CPU0! Receiver returns 0!
    mov rax, 3
    mov rdi, 1
    lea rsi, [rsp - 64]
    int 0x80

    ; Save return RAX at [rsp - 32]
    mov [rsp - 32], rax

    ; Verify message
    cmp rax, 0
    jne .rx_fail
    cmp qword [rsp - 64], 1
    jne .rx_fail
    cmp qword [rsp - 56], 0x1234
    jne .rx_fail
    cmp qword [rsp - 48], 0x5678
    jne .rx_fail
    cmp qword [rsp - 40], 0x9ABC
    jne .rx_fail

    ; Mark Test B passed at [rsp - 8]
    mov qword [rsp - 8], 0xCAFEBABE00000002

    ; Call SYS_DEBUG_WRITE to report Receiver verified Test B
    mov rax, 1                  ; SYS_DEBUG_WRITE
    lea rdi, [rel .msg_rx_verified_b]
    mov rsi, .msg_rx_verified_b_len
    int 0x80

    ; ---------------------------------------------------------
    ; PHASE 3: TEST C (Partner Exit -> ECONNRESET)
    ; ---------------------------------------------------------
    ; Clear receive buffer again
    mov qword [rsp - 64], 0
    mov qword [rsp - 56], 0
    mov qword [rsp - 48], 0
    mov qword [rsp - 40], 0

    ; Call SYS_IPC_RECV (rax=3, rdi=1, rsi=rsp-64)
    ; Receiver BLOCKS on CPU1!
    mov rax, 3
    mov rdi, 1
    lea rsi, [rsp - 64]
    int 0x80

    ; Resumes here when partner (Sender) calls SYS_EXIT(0x55)
    ; Check if RAX == -104 (SYSCALL_ECONNRESET)
    cmp rax, -104
    jne .rx_fail

    ; Mark Test C passed at [rsp - 16]
    mov qword [rsp - 16], 0xCAFEBABE00000003

    ; Call SYS_DEBUG_WRITE to report Receiver woke with ECONNRESET
    mov rax, 1                  ; SYS_DEBUG_WRITE
    lea rdi, [rel .msg_rx_partner_exit]
    mov rsi, .msg_rx_partner_exit_len
    int 0x80

.rx_loop_done:
    pause
    jmp .rx_loop_done

.rx_fail:
    mov qword [rsp - 8], 0xDEADBEEF00000001
.rx_fail_loop:
    pause
    jmp .rx_fail_loop

.msg_rx_verified_a:
    db "[IPC-RENDEZVOUS] receiver -> MESSAGE VERIFIED", 10
.msg_rx_verified_a_len equ $ - .msg_rx_verified_a

.msg_rx_verified_b:
    db "[IPC-RENDEZVOUS] receiver -> WOKEN", 10, "[IPC-RENDEZVOUS] receiver -> MESSAGE VERIFIED", 10
.msg_rx_verified_b_len equ $ - .msg_rx_verified_b

.msg_rx_partner_exit:
    db "[IPC-RENDEZVOUS] receiver -> WOKEN", 10, "[IPC-RENDEZVOUS] receiver -> RAX = -104 (ECONNRESET)", 10, "[IPC-RENDEZVOUS] RESULT -> IPC PARTNER EXIT OK", 10, 10
.msg_rx_partner_exit_len equ $ - .msg_rx_partner_exit

user_ipc_receiver_code_end:


; ============================================================
; User IPC Sender payload (executed in Ring 3 at 0x00400000)
; ============================================================
user_ipc_sender_code_start:
    ; ---------------------------------------------------------
    ; PHASE 1: TEST A (Receiver blocks first, Sender sends second)
    ; ---------------------------------------------------------
    ; Setup payload at [rsp - 64]
    mov qword [rsp - 64], 1               ; type = 1
    mov qword [rsp - 56], 0x1234          ; arg0 = 0x1234
    mov qword [rsp - 48], 0x5678          ; arg1 = 0x5678
    mov qword [rsp - 40], 0x9ABC          ; arg2 = 0x9ABC

    ; Call SYS_IPC_SEND (rax=2, rdi=1, rsi=rsp-64)
    ; Receiver is already waiting on CPU1 -> Rendezvous match!
    ; Message delivered! Receiver woken on CPU1! Sender returns 0!
    mov rax, 2
    mov rdi, 1
    lea rsi, [rsp - 64]
    int 0x80

    ; Save return RAX at [rsp - 16]
    mov [rsp - 16], rax

    cmp rax, 0
    jne .tx_fail

    ; Mark Test A passed at [rsp - 24]
    mov qword [rsp - 24], 0xCAFEBABE00000001

    ; Call SYS_DEBUG_WRITE to report Sender Test A success
    mov rax, 1                  ; SYS_DEBUG_WRITE
    lea rdi, [rel .msg_tx_return_a]
    mov rsi, .msg_tx_return_a_len
    int 0x80

    ; Wait for Receiver to verify Test A and enter Phase 2 delay
    mov rcx, 250000
.delay_spin_a:
    pause
    dec rcx
    jnz .delay_spin_a

    ; ---------------------------------------------------------
    ; PHASE 2: TEST B (Sender blocks first, Receiver receives second)
    ; ---------------------------------------------------------
    ; Setup payload at [rsp - 64]
    mov qword [rsp - 64], 1               ; type = 1
    mov qword [rsp - 56], 0x1234          ; arg0 = 0x1234
    mov qword [rsp - 48], 0x5678          ; arg1 = 0x5678
    mov qword [rsp - 40], 0x9ABC          ; arg2 = 0x9ABC

    ; Call SYS_IPC_SEND (rax=2, rdi=1, rsi=rsp-64)
    ; Receiver has NOT called recv yet -> Sender BLOCKS on CPU0!
    mov rax, 2
    mov rdi, 1
    lea rsi, [rsp - 64]
    int 0x80

    ; Resumes here after Receiver calls SYS_IPC_RECV and wakes Sender!
    ; Save return RAX at [rsp - 32]
    mov [rsp - 32], rax

    cmp rax, 0
    jne .tx_fail

    ; Mark Test B passed at [rsp - 8]
    mov qword [rsp - 8], 0xCAFEBABE00000002

    ; Call SYS_DEBUG_WRITE to report Sender Test B resume & RAX=0 & RESULT OK
    mov rax, 1                  ; SYS_DEBUG_WRITE
    lea rdi, [rel .msg_tx_woken_b]
    mov rsi, .msg_tx_woken_b_len
    int 0x80

    ; Give Receiver time to execute SYS_IPC_RECV and enter THREAD_BLOCKED on CPU1
    mov rcx, 1000000
.delay_spin_c:
    pause
    dec rcx
    jnz .delay_spin_c

    ; Ring 3 Minimal Test: SYS_EXIT with exit status = 0x55
    mov rax, 4                  ; SYS_EXIT
    mov rdi, 0x55               ; exit status 0x55
    int 0x80

.tx_loop_done:
    pause
    jmp .tx_loop_done

.tx_fail:
    mov qword [rsp - 8], 0xDEADBEEF00000002
.tx_fail_loop:
    pause
    jmp .tx_fail_loop

.msg_tx_return_a:
    db "[IPC-RENDEZVOUS] sender -> SEND RETURN = 0", 10, "[IPC-RENDEZVOUS] sender -> RAX = 0", 10
.msg_tx_return_a_len equ $ - .msg_tx_return_a

.msg_tx_woken_b:
    db "[IPC-RENDEZVOUS] sender -> WOKEN", 10, "[IPC-RENDEZVOUS] sender -> SEND RETURN = 0", 10, "[IPC-RENDEZVOUS] sender -> RAX = 0", 10, "[IPC-RENDEZVOUS] RESULT -> IPC REAL RENDEZVOUS OK", 10, 10
.msg_tx_woken_b_len equ $ - .msg_tx_woken_b

user_ipc_sender_code_end:


section .bss
align 8
test_saved_rsp:    resq 1
test_recovery_rip: resq 1

section .note.GNU-stack noalloc noexec nowrite progbits