CC  = gcc
ASM = nasm
LD  = ld
GDB = gdb


CFLAGS = -std=c17 \
         -ffreestanding \
         -g \
         -m64 \
         -mcmodel=kernel \
         -fno-pie \
         -mno-red-zone \
         -nostdlib \
         -mno-mmx \
         -mno-sse \
         -mno-sse2 \
         -mno-80387 \
         -fno-stack-protector \
         -fcf-protection=none \
         -Wall \
         -Wextra \
         -Werror \
         -Iinclude \
         -MMD \
         -MP


LDFLAGS = -T linker.ld \
          -nostdlib


C_SOURCES = $(wildcard kernel/*.c) \
            $(wildcard drivers/*.c) \
            $(wildcard interrupts/*.c) \
            $(wildcard memory/*.c) \
            $(wildcard process/*.c) \
            $(wildcard thread/*.c)


ASM_SOURCES = boot/kernel_entry.asm \
              boot/ap_trampoline.asm \
              $(wildcard interrupts/*.asm) \
              $(wildcard kernel/*.asm) \
              user/user_entry.asm


C_OBJECTS = $(C_SOURCES:.c=.o)

ASM_OBJECTS = $(ASM_SOURCES:.asm=.o)

DEPS = $(C_OBJECTS:.o=.d)


.PHONY: all iso run debug gdb clean


all: kernel.bin


%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@


%.o: %.asm
	$(ASM) -f elf64 -g -F dwarf $< -o $@


kernel.bin: $(ASM_OBJECTS) $(C_OBJECTS)
	$(LD) $(LDFLAGS) -o $@ $^


iso: MicroKernel.iso


MicroKernel.iso: kernel.bin boot/grub.cfg
	mkdir -p iso/boot/grub
	cp kernel.bin iso/boot/kernel.bin
	cp boot/grub.cfg iso/boot/grub/grub.cfg
	grub-mkrescue -o $@ iso


# Default SMP width for QEMU boots.
# BiteOS scheduler self-tests currently require:
#   affinity        >= 2 online CPUs (CPU0/CPU1)
#   migration       >= 3 online CPUs (CPU0..CPU2)
#   migration-stress / integrated >= 4 online CPUs (CPU0..CPU3)
# Prefer 4 so `make run` matches what the kernel tests gate on.
# Override with: make run SMP=2
SMP ?= 4

run: MicroKernel.iso
	qemu-system-x86_64 \
		-cdrom MicroKernel.iso \
		-boot d \
		-smp $(SMP) \
		-serial file:serial.log


debug: MicroKernel.iso
	qemu-system-x86_64 \
		-cdrom MicroKernel.iso \
		-boot d \
		-smp $(SMP) \
		-serial stdio \
		-s \
		-S


gdb: kernel.bin
	$(GDB) kernel.bin \
		-ex "target remote :1234"


clean:
	rm -f $(C_OBJECTS) \
	      $(ASM_OBJECTS) \
	      $(DEPS) \
	      kernel.bin \
	      MicroKernel.iso

	rm -rf iso


-include $(DEPS)