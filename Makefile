CC  = gcc
ASM = nasm
LD  = ld

CFLAGS  = -std=c17 -ffreestanding -m64 -fno-pie -mno-red-zone -nostdlib \
          -fno-stack-protector -fcf-protection=none -Wall -Wextra -Iinclude
LDFLAGS = -T linker.ld -nostdlib

C_SOURCES   = $(wildcard kernel/*.c) $(wildcard drivers/*.c) $(wildcard interrupts/*.c)
ASM_SOURCES = boot/kernel_entry.asm $(wildcard interrupts/*.asm)

C_OBJECTS   = $(C_SOURCES:.c=.o)
ASM_OBJECTS = $(ASM_SOURCES:.asm=.o)

all: kernel.bin

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.asm
	$(ASM) -f elf64 $< -o $@

kernel.bin: $(ASM_OBJECTS) $(C_OBJECTS)
	$(LD) $(LDFLAGS) -o kernel.bin $(ASM_OBJECTS) $(C_OBJECTS)

iso: kernel.bin
	mkdir -p iso/boot/grub
	cp kernel.bin iso/boot/kernel.bin
	cp boot/grub.cfg iso/boot/grub/grub.cfg
	grub-mkrescue -o MicroKernel.iso iso

run: iso
	qemu-system-x86_64 -cdrom MicroKernel.iso -boot d -serial stdio

clean:
	rm -f kernel/*.o drivers/*.o interrupts/*.o boot/*.o kernel.bin MicroKernel.iso
	rm -rf iso