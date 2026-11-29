# BiteOS

A from-scratch **x86_64 operating system kernel** written in freestanding C17 and NASM assembly, with no external libraries. It boots through GRUB (Multiboot) and is built and tested under QEMU.

> **Status:** educational, work in progress. Built to learn how hardware, memory and concurrency really work.

## Features

| Area | What is implemented |
|---|---|
| Boot | Multiboot entry, 64-bit long mode setup, AP (secondary CPU) trampoline |
| CPU & interrupts | GDT, IDT, ISRs, PIC, TSS, CPUID detection |
| Multiprocessing | ACPI parsing, local APIC, SMP bring-up, spinlocks, atomics, TLB handling |
| Memory | Physical memory manager, virtual memory manager (paging), kernel heap, per-process address spaces, kernel stacks |
| Scheduling | Processes, threads, context switching, per-CPU run queues, preemptive round-robin scheduler, scheduler benchmark |
| User space | Ring 3 entry, system calls, ELF parsing, IPC |
| Drivers | VGA text mode, serial port, keyboard, timer |

## Project layout

```text
boot/        entry point, AP trampoline, GRUB config
kernel/      core kernel: scheduler, SMP, ACPI/APIC, IPC, syscalls, TLB
memory/      PMM, VMM, heap, address spaces, user-space memory
interrupts/  GDT, IDT, ISR, PIC, TSS
drivers/     VGA, serial, keyboard, timer
process/     process management
thread/      thread management
user/        user-mode entry
scripts/     QEMU-based test runners and checks
include/     headers
```

## Build and run

Requirements (Debian/Ubuntu): `build-essential nasm xorriso grub-pc-bin grub-common mtools qemu-system-x86 python3`

```bash
make iso        # build the bootable ISO
make run        # boot in QEMU (self-test suite enabled)
make run-notest # boot without the self-test suite
make clean
```

## Tests

Tests run the kernel under QEMU and check its serial output.

```bash
make test              # boot self-tests
make test-smp-matrix   # SMP with 1, 2 and 8 CPUs
make test-negative-cpu # negative CPU bootstrap cases
make test-ap-timeout   # AP startup timeout fail-stop
make test-elf-parser   # ELF parser unit tests
```

The same steps are defined in the GitHub Actions workflow (`.github/workflows/ci.yml`).

## What I learned

How a machine boots, how paging and TLBs work, why concurrency bugs on multiple CPUs are hard to reproduce, and how to test a kernel automatically.

## Author

Silvio Ferro - [GitHub](https://github.com/sferroo)
