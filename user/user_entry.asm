bits 64

global user_entry


user_entry:

.loop:

    jmp .loop


section .note.GNU-stack noalloc noexec nowrite progbits