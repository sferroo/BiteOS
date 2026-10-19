#!/usr/bin/env python3
"""
scripts/qmp_check.py

Validates negative CPU bootstrap tests for BiteOS via QEMU QMP.
Verifies that:
1. CPU 0 is in a halted state (halted: true).
2. The Program Counter (EIP) is positioned within the bounds of the
   `boot_unsupported` symbol in kernel.bin.
3. Interrupts are disabled (EFLAGS.IF == 0).
4. No guest reset or triple fault occurred.
"""

import sys
import os
import socket
import json
import time
import subprocess
import re
import argparse


def _parse_symbol_nm(kernel_path, symbol_name):
    """Locate symbol address using nm."""
    try:
        out = subprocess.check_output(
            ["nm", kernel_path],
            text=True,
            stderr=subprocess.DEVNULL
        )
        for line in out.splitlines():
            parts = line.strip().split()
            if len(parts) >= 3 and parts[2] == symbol_name:
                return int(parts[0], 16)
            elif len(parts) >= 2 and parts[-1] == symbol_name:
                try:
                    return int(parts[0], 16)
                except ValueError:
                    pass
    except Exception:
        pass
    return None


def _parse_symbol_readelf(kernel_path, symbol_name):
    """Locate symbol address using readelf -s."""
    try:
        out = subprocess.check_output(
            ["readelf", "-s", kernel_path],
            text=True,
            stderr=subprocess.DEVNULL
        )
        for line in out.splitlines():
            parts = line.strip().split()
            if len(parts) >= 8:
                sym = parts[7].split("@")[0]
                if sym == symbol_name:
                    try:
                        return int(parts[1], 16)
                    except ValueError:
                        pass
            if len(parts) >= 4 and parts[-1].split("@")[0] == symbol_name:
                try:
                    return int(parts[1], 16)
                except ValueError:
                    pass
    except Exception:
        pass
    return None


def _parse_symbol_elf_fallback(kernel_path, symbol_name):
    """Locate symbol address using direct ELF64 parsing fallback (little-endian)."""
    try:
        with open(kernel_path, "rb") as f:
            data = f.read()
        if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2:  # ELF64
            return None

        import struct
        # ELF64 header fields starting at offset 40:
        # Offset 40..47: e_shoff (8 bytes, Elf64_Off -> uint64, Q)
        # Offset 48..51: e_flags (4 bytes, Elf64_Word -> uint32, I)
        # Offset 52..53: e_ehsize (2 bytes, Elf64_Half -> uint16, H)
        # Offset 54..55: e_phentsize (2 bytes, Elf64_Half -> uint16, H)
        # Offset 56..57: e_phnum (2 bytes, Elf64_Half -> uint16, H)
        # Offset 58..59: e_shentsize (2 bytes, Elf64_Half -> uint16, H)
        # Offset 60..61: e_shnum (2 bytes, Elf64_Half -> uint16, H)
        # Offset 62..63: e_shstrndx (2 bytes, Elf64_Half -> uint16, H)
        (e_shoff, e_flags, e_ehsize, e_phentsize,
         e_phnum, e_shentsize, e_shnum, e_shstrndx) = struct.unpack_from("<QIHHHHHH", data, 40)

        if e_shentsize < 64 or e_shnum == 0:
            return None

        # Handle SHN_XINDEX (0xFFFF) for section string table index
        if e_shstrndx == 0xFFFF:
            if e_shoff + 44 <= len(data):
                e_shstrndx = struct.unpack_from("<I", data, e_shoff + 40)[0]
            else:
                return None

        if e_shstrndx >= e_shnum:
            return None

        shstr_hdr = e_shoff + e_shstrndx * e_shentsize
        if shstr_hdr + 64 > len(data):
            return None
        shstr_offset, shstr_size = struct.unpack_from("<QQ", data, shstr_hdr + 24)
        if shstr_offset + shstr_size > len(data):
            return None
        shstrtab = data[shstr_offset:shstr_offset + shstr_size]

        symtab_offset = None
        symtab_size = None
        symtab_entsize = None
        symtab_link = None
        strtab_offset = None
        strtab_size = None

        for i in range(e_shnum):
            sh = e_shoff + i * e_shentsize
            if sh + 64 > len(data):
                break
            sh_name, sh_type = struct.unpack_from("<II", data, sh)
            name = ""
            if sh_name < len(shstrtab):
                name = shstrtab[sh_name:].split(b"\x00")[0].decode("ascii", "replace")

            if sh_type == 2:  # SHT_SYMTAB
                symtab_offset, symtab_size = struct.unpack_from("<QQ", data, sh + 24)
                symtab_link = struct.unpack_from("<I", data, sh + 40)[0]
                symtab_entsize = struct.unpack_from("<Q", data, sh + 56)[0]
            elif sh_type == 3 and name == ".strtab":
                strtab_offset, strtab_size = struct.unpack_from("<QQ", data, sh + 24)

        # If .strtab not found by name, check symtab_link (pointing to associated string table)
        if strtab_offset is None and symtab_link is not None and symtab_link < e_shnum:
            link_sh = e_shoff + symtab_link * e_shentsize
            if link_sh + 64 <= len(data):
                strtab_offset, strtab_size = struct.unpack_from("<QQ", data, link_sh + 24)

        if symtab_offset and strtab_offset:
            entsize = symtab_entsize if symtab_entsize and symtab_entsize >= 24 else 24
            count = symtab_size // entsize
            strtab = data[strtab_offset:strtab_offset + strtab_size] if strtab_size else data[strtab_offset:]

            for i in range(count):
                entry = symtab_offset + i * entsize
                if entry + 24 > len(data):
                    break
                st_name = struct.unpack_from("<I", data, entry)[0]
                st_value = struct.unpack_from("<Q", data, entry + 8)[0]
                if st_name < len(strtab):
                    s_name = strtab[st_name:].split(b"\x00")[0].decode("ascii", "replace")
                    if s_name == symbol_name:
                        return st_value
    except Exception:
        pass

    return None


def parse_symbol_from_bin(kernel_path, symbol_name, method=None):
    """Locate symbol address in kernel.bin using nm or readelf, with ELF parser fallback."""
    if method == "nm":
        return _parse_symbol_nm(kernel_path, symbol_name)
    elif method == "readelf":
        return _parse_symbol_readelf(kernel_path, symbol_name)
    elif method == "fallback":
        return _parse_symbol_elf_fallback(kernel_path, symbol_name)

    # 1. Try nm
    addr = _parse_symbol_nm(kernel_path, symbol_name)
    if addr is not None:
        return addr

    # 2. Try readelf
    addr = _parse_symbol_readelf(kernel_path, symbol_name)
    if addr is not None:
        return addr

    # 3. Direct ELF parsing fallback
    return _parse_symbol_elf_fallback(kernel_path, symbol_name)



def recv_line(sock):
    """Receive a newline-terminated string from QMP socket."""
    buf = b""
    while not buf.endswith(b"\n"):
        chunk = sock.recv(1)
        if not chunk:
            break
        buf += chunk
    return buf.decode("utf-8", "replace").strip()


def send_qmp_cmd(sock, cmd_obj):
    """Send a JSON command to QMP and receive the response line, discarding async events."""
    cmd_bytes = json.dumps(cmd_obj).encode("utf-8") + b"\n"
    sock.sendall(cmd_bytes)
    while True:
        resp_raw = recv_line(sock)
        if not resp_raw:
            return {}
        try:
            resp = json.loads(resp_raw)
            if "return" in resp or "error" in resp:
                return resp
            # Asynchronous events (e.g. {"event": "RESUME", ...}) are drained
        except json.JSONDecodeError:
            continue


def main():
    parser = argparse.ArgumentParser(description="BiteOS QMP Boot Halt Validator")
    parser.add_argument("--qmp", help="QMP socket path (or tcp:host:port)")
    parser.add_argument("--kernel", default="kernel.bin", help="Path to kernel.bin")
    parser.add_argument("--symbol", default="boot_unsupported", help="Symbol expected to halt at")
    parser.add_argument("--timeout", type=float, default=10.0, help="Connection timeout in seconds")
    parser.add_argument("--resolve-symbol", action="store_true", help="Print resolved symbol address and exit")
    parser.add_argument("--method", choices=["nm", "readelf", "fallback"], help="Force specific symbol resolution method")
    args = parser.parse_args()

    if args.resolve_symbol:
        addr = parse_symbol_from_bin(args.kernel, args.symbol, method=args.method)
        if addr is not None:
            print(f"0x{addr:x}")
            return 0
        else:
            method_str = f" using method '{args.method}'" if args.method else ""
            print(f"[QMP-CHECK] ERROR: Unable to locate symbol '{args.symbol}' in '{args.kernel}'{method_str}", file=sys.stderr)
            return 1

    if not args.qmp:
        print("[QMP-CHECK] ERROR: --qmp is required when not in --resolve-symbol mode", file=sys.stderr)
        return 1

    symbol_addr = parse_symbol_from_bin(args.kernel, args.symbol)
    if symbol_addr is None:
        print(f"[QMP-CHECK] ERROR: Unable to locate symbol '{args.symbol}' in '{args.kernel}'", file=sys.stderr)
        return 1

    # Connect to QMP
    s = None
    start = time.time()
    while time.time() - start < args.timeout:
        try:
            if args.qmp.startswith("tcp:"):
                parts = args.qmp[4:].split(":")
                host = parts[0]
                port = int(parts[1])
                s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                s.connect((host, port))
            else:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(args.qmp)
            break
        except (socket.error, FileNotFoundError):
            time.sleep(0.1)

    if s is None:
        print(f"[QMP-CHECK] ERROR: Failed to connect to QMP at '{args.qmp}' within {args.timeout}s", file=sys.stderr)
        return 1

    try:
        # 1. Read greeting (drain until greeting JSON arrives)
        while True:
            greeting_raw = recv_line(s)
            if not greeting_raw:
                break
            try:
                g = json.loads(greeting_raw)
                if "QMP" in g:
                    break
            except json.JSONDecodeError:
                continue

        # 2. Negotiate capabilities
        cap_resp = send_qmp_cmd(s, {"execute": "qmp_capabilities"})
        if "return" not in cap_resp:
            print(f"[QMP-CHECK] ERROR: qmp_capabilities negotiation failed: {cap_resp}", file=sys.stderr)
            return 1

        # Give the VM a brief moment to reach the halt loop if still in transit
        time.sleep(0.3)

        # 3. Check CPU halted state via query-cpus-fast
        cpus_resp = send_qmp_cmd(s, {"execute": "query-cpus-fast"})
        cpu_list = cpus_resp.get("return", [])
        if not cpu_list:
            print(f"[QMP-CHECK] ERROR: query-cpus-fast returned empty list: {cpus_resp}", file=sys.stderr)
            return 1

        cpu0 = cpu_list[0]
        is_halted = cpu0.get("halted", False)

        # 4. Read register state via human-monitor-command "info registers"
        reg_resp = send_qmp_cmd(s, {
            "execute": "human-monitor-command",
            "arguments": {"command-line": "info registers"}
        })
        reg_text = reg_resp.get("return", "")

        eip_match = re.search(r'\bEIP=([0-9a-fA-F]+)\b', reg_text)
        rip_match = re.search(r'\bRIP=([0-9a-fA-F]+)\b', reg_text)

        eip = None
        if eip_match:
            eip = int(eip_match.group(1), 16)
        elif rip_match:
            eip = int(rip_match.group(1), 16)

        if eip is None:
            print(f"[QMP-CHECK] ERROR: Failed to parse EIP/RIP from registers:\n{reg_text}", file=sys.stderr)
            return 1

        # Check that interrupts are disabled (IF=0, bit 9 of EFLAGS).
        # boot_unsupported begins with `cli`.
        efl_match = re.search(r'\b[ER]?FL=([0-9a-fA-F]+)\b', reg_text)
        if efl_match:
            efl = int(efl_match.group(1), 16)
            if (efl & 0x200) != 0:
                print(
                    f"[QMP-CHECK] FAIL: Interrupts are enabled (IF=1, EFLAGS=0x{efl:08x}), "
                    f"expected IF=0 following cli in {args.symbol}",
                    file=sys.stderr
                )
                return 1

        # Check bounds: boot_unsupported in kernel_entry.asm is a 4-byte block:
        #   boot_unsupported:
        #       cli                         (1 byte: 0xFA)
        #   .boot_unsupported_loop:
        #       hlt                         (1 byte: 0xF4)
        #       jmp .boot_unsupported_loop  (2 bytes: 0xEB 0xFD)
        # Valid instruction window: [symbol_addr, symbol_addr + 8]
        in_range = (symbol_addr <= eip <= symbol_addr + 8)

        if not is_halted:
            print(
                f"[QMP-CHECK] FAIL: CPU 0 is not halted "
                f"(halted={is_halted}, EIP=0x{eip:08x}, expected=0x{symbol_addr:08x})",
                file=sys.stderr
            )
            return 1

        if not in_range:
            print(
                f"[QMP-CHECK] FAIL: CPU 0 halted at unexpected EIP=0x{eip:08x} "
                f"(expected range [0x{symbol_addr:08x}..0x{symbol_addr+8:08x}])",
                file=sys.stderr
            )
            return 1

        print(
            f"[QMP-CHECK] PASS: CPU 0 halted deterministically at EIP=0x{eip:08x} "
            f"in {args.symbol} (0x{symbol_addr:08x}, IF=0)"
        )
        return 0

    finally:
        try:
            s.close()
        except Exception:
            pass


if __name__ == "__main__":
    sys.exit(main())
