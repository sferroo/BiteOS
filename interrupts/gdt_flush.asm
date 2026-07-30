bits 64
global gdt_flush
gdt_flush:
    lgdt [rdi]              ; rdi = puntatore alla struttura {limit, base} (System V ABI: 1° arg)

    mov ax, 0x10             ; selettore dati kernel
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    push qword 0x08           ; nuovo selettore codice kernel
    lea rax, [rel .reload_cs]
    push rax
    o64 retf                 ; far return: forza il reload di CS con il nuovo selettore
.reload_cs:
    ret