bits 16

%define AP_STACK_COUNT 64
%define AP_STACK_SIZE  16384

section .ap_trampoline
align 4096

global ap_trampoline_start
global ap_trampoline_end

extern ap_entry
extern p4_table


ap_trampoline_start:

    cli
    cld

    xor ax, ax

    mov ds, ax
    mov es, ax
    mov ss, ax

    mov sp, 0x7000


    ; ============================================================
    ; Enable A20
    ; ============================================================

    in al, 0x92
    or al, 00000010b
    and al, 11111110b
    out 0x92, al


    ; ============================================================
    ; Load AP bootstrap GDT
    ; ============================================================

    lgdt [ap_gdt_pointer]


    ; ============================================================
    ; Enter protected mode
    ; ============================================================

    mov eax, cr0
    or eax, 1
    mov cr0, eax

    ; IMPORTANT:
    ; 0x08 = 32-bit protected-mode code descriptor.

    jmp 0x08:ap_protected_mode


; =================================================================
; 32-bit protected mode
; =================================================================

bits 32

ap_protected_mode:

    mov ax, 0x10

    mov ds, ax
    mov es, ax
    mov ss, ax

    mov esp, 0x7000


    ; ============================================================
    ; VALIDATE AP CPU FEATURES BEFORE ENABLING LONG MODE
    ; ============================================================
    ; APs must support the same paging mode as the BSP. Fail
    ; closed here instead of taking an exception on WRMSR or the
    ; transition to long mode.

    ; PAE and 2 MiB page support.
    mov eax, 1
    cpuid
    test edx, (1 << 6)
    jz .ap_unsupported_cpu
    test edx, (1 << 3)
    jz .ap_unsupported_cpu

    ; Long mode and NX support.
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb .ap_unsupported_cpu

    mov eax, 0x80000001
    cpuid
    test edx, (1 << 29)
    jz .ap_unsupported_cpu
    test edx, (1 << 20)
    jz .ap_unsupported_cpu


    ; ============================================================
    ; Load bootstrap PML4
    ; ============================================================

    mov eax, p4_table
    mov cr3, eax


    ; ============================================================
    ; Enable PAE
    ; ============================================================

    mov eax, cr4
    or eax, (1 << 5)
    mov cr4, eax


    ; ============================================================
    ; Enable Long Mode
    ; ============================================================

    mov ecx, 0xC0000080

    rdmsr

    or eax, (1 << 8)      ; LME
    or eax, (1 << 11)     ; NXE

    wrmsr


    ; ============================================================
    ; Enable paging
    ; ============================================================

    mov eax, cr0
    or eax, (1 << 31)
    mov cr0, eax


    ; ============================================================
    ; Enter 64-bit long mode
    ; ============================================================

    ; 0x18 = 64-bit code descriptor.

    jmp 0x18:ap_long_mode


.ap_unsupported_cpu:
    cli
.ap_unsupported_cpu_halt:
    hlt
    jmp .ap_unsupported_cpu_halt


; =================================================================
; 64-bit long mode
; =================================================================

bits 64

ap_long_mode:

    mov ax, 0x10

    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax


    ; ============================================================
    ; Per-CPU trampoline stack
    ; ============================================================
    ;
    ; IMPORTANT:
    ;
    ; The previous implementation used a single shared symbol
    ; (ap_stack_top) as the boot stack for every AP. No AP ever
    ; switches away from this stack afterwards -- ap_entry() runs
    ; entirely on it, including its "wait for scheduler ready"
    ; spin loop.
    ;
    ; With a single AP (-smp 2) this was never a problem: there
    ; was no concurrent user. With multiple APs (-smp 4), once
    ; every AP is released from the scheduler-ready gate they all
    ; resume executing C code (sti, apic_timer_start, ...) at
    ; roughly the same time, all still on that same shared stack
    ; memory -- corrupting each other's return addresses and
    ; local variables. This produced the intermittent #GP /
    ; invalid-opcode faults observed on different CPUs from one
    ; boot to the next.
    ;
    ; Fix: give every AP a private stack slot, assigned through
    ; an atomic increment. This needs no APIC-ID mapping and is
    ; correct whether APs start sequentially or concurrently.
    ; ============================================================

    mov eax, 1
    lock xadd [ap_stack_index], eax

    ; eax = this AP's unique slot index (0-based).
    ; Must match include/cpu.h CPU_MAX (64). Never wrap: wrapping
    ; would alias stacks (AP 8 shares AP 0's stack) and corrupt
    ; concurrent APs under -smp > AP_STACK_COUNT.
    cmp eax, AP_STACK_COUNT
    jae ap_stack_exhausted

    mov edx, AP_STACK_SIZE
    mul edx                      ; eax = index * AP_STACK_SIZE

    lea rsp, [ap_boot_stacks + rax + AP_STACK_SIZE]

    and rsp, -16


    ; ============================================================
    ; Enter C
    ; ============================================================

    mov rax, ap_entry
    call rax


.ap_hang:

    cli
    hlt
    jmp .ap_hang


; =================================================================
; AP bootstrap GDT
;
; 0x00 = NULL
; 0x08 = 32-bit CODE
; 0x10 = DATA
; 0x18 = 64-bit CODE
; =================================================================

align 8

ap_gdt:

    ; ------------------------------------------------------------
    ; 0x00 - NULL
    ; ------------------------------------------------------------

    dq 0


    ; ------------------------------------------------------------
    ; 0x08 - 32-bit protected-mode CODE
    ;
    ; base  = 0
    ; limit = 4 GiB
    ; P     = 1
    ; DPL   = 0
    ; S     = 1
    ; Type  = executable/readable
    ; D     = 1
    ; L     = 0
    ; G     = 1
    ; ------------------------------------------------------------

    dq 0x00CF9A000000FFFF


    ; ------------------------------------------------------------
    ; 0x10 - DATA
    ;
    ; base  = 0
    ; limit = 4 GiB
    ; P     = 1
    ; DPL   = 0
    ; S     = 1
    ; Type  = writable
    ; D     = 1
    ; G     = 1
    ; ------------------------------------------------------------

    dq 0x00CF92000000FFFF


    ; ------------------------------------------------------------
    ; 0x18 - 64-bit CODE
    ;
    ; L = 1
    ; D = 0
    ; G = 1
    ; P = 1
    ; DPL = 0
    ; executable/readable
    ; ------------------------------------------------------------

    dq 0x00AF9A000000FFFF


ap_gdt_pointer:

    dw ap_gdt_end - ap_gdt - 1
    dd ap_gdt

ap_gdt_end:


; No private trampoline stack left (AP index >= AP_STACK_COUNT).
; Halt rather than wrap onto another AP's stack.
ap_stack_exhausted:
    cli
.ap_stack_hang:
    hlt
    jmp .ap_stack_hang

ap_trampoline_end:


; =================================================================
; Per-AP boot stacks
; =================================================================
;
; Lives in the normal kernel image (.bss), NOT inside the
; ap_trampoline_start/ap_trampoline_end range, so it does not
; bloat whatever fixed-size copy places the trampoline blob into
; low memory.
;
; AP_STACK_COUNT must equal include/cpu.h CPU_MAX (currently 64).
; Overflow hangs in ap_stack_exhausted (no wrap/alias). 16 KiB
; per AP mirrors the TSS emergency stack size used elsewhere.
; =================================================================

section .bss
align 16

ap_boot_stacks:
    resb AP_STACK_SIZE * AP_STACK_COUNT

ap_stack_index:
    resd 1


section .note.GNU-stack noalloc noexec nowrite progbits
