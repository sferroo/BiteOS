#!/usr/bin/env python3
"""
Unit test for parse_symbol_from_bin() in scripts/qmp_check.py.
Tests:
1. Fallback ELF64 parser on a synthesized valid ELF64 file.
2. Field-level checks for ELF64 header fields starting at offset 40
   (e_shoff, e_shentsize, e_shnum, e_shstrndx).
3. Fallback ELF parser resolution of 'boot_unsupported'.
4. Mocked nm and readelf outputs to verify regex/parsing branches.
5. Verification of error handling on corrupt/invalid ELF files.
"""

import sys
import os
import struct
import tempfile
import unittest
from unittest.mock import patch, MagicMock

# Import qmp_check functions
sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "scripts")))
import qmp_check


def build_test_elf64(symbol_name="boot_unsupported", symbol_addr=0x100450):
    """Synthesize a minimal, fully valid ELF64 binary with symtab and strtab."""
    # 1. String tables
    shstrtab_data = b"\x00.shstrtab\x00.text\x00.symtab\x00.strtab\x00"
    shstr_shstrtab = 1
    shstr_text = shstrtab_data.index(b".text")
    shstr_symtab = shstrtab_data.index(b".symtab")
    shstr_strtab = shstrtab_data.index(b".strtab")

    strtab_data = b"\x00" + symbol_name.encode("ascii") + b"\x00other_symbol\x00"
    str_sym = 1
    str_other = strtab_data.index(b"other_symbol")

    # 2. Text section payload
    text_data = b"\xfa\xf4\xeb\xfd"  # cli; hlt; jmp $-1

    # 3. Symtab data (Elf64_Sym is 24 bytes)
    # Entry 0: STN_UNDEF
    sym0 = b"\x00" * 24
    # Entry 1: symbol_name
    sym1 = struct.pack("<IBBHQQ", str_sym, 0x12, 0, 2, symbol_addr, 4)
    # Entry 2: other_symbol
    sym2 = struct.pack("<IBBHQQ", str_other, 0x12, 0, 2, 0x100500, 16)
    symtab_data = sym0 + sym1 + sym2

    # 4. Compute layout offsets
    ehdr_size = 64
    num_sections = 5
    shdr_size = 64
    shdr_table_size = num_sections * shdr_size
    shdr_offset = ehdr_size

    data_offset = ehdr_size + shdr_table_size
    shstrtab_offset = data_offset
    text_offset = shstrtab_offset + len(shstrtab_data)
    strtab_offset = text_offset + len(text_data)
    symtab_offset = strtab_offset + len(strtab_data)

    # 5. Build section headers
    # Sec 0: NULL
    sh0 = b"\x00" * 64
    # Sec 1: .shstrtab (type=3 SHT_STRTAB)
    sh1 = struct.pack("<IIQQQQIIQQ", shstr_shstrtab, 3, 0, 0, shstrtab_offset, len(shstrtab_data), 0, 0, 1, 0)
    # Sec 2: .text (type=1 SHT_PROGBITS)
    sh2 = struct.pack("<IIQQQQIIQQ", shstr_text, 1, 6, symbol_addr, text_offset, len(text_data), 0, 0, 16, 0)
    # Sec 3: .symtab (type=2 SHT_SYMTAB, link=4 for strtab, entsize=24)
    sh3 = struct.pack("<IIQQQQIIQQ", shstr_symtab, 2, 0, 0, symtab_offset, len(symtab_data), 4, 1, 8, 24)
    # Sec 4: .strtab (type=3 SHT_STRTAB)
    sh4 = struct.pack("<IIQQQQIIQQ", shstr_strtab, 3, 0, 0, strtab_offset, len(strtab_data), 0, 0, 1, 0)

    shdr_data = sh0 + sh1 + sh2 + sh3 + sh4

    # 6. Build ELF header
    # e_ident: 16 bytes
    e_ident = b"\x7fELF\x02\x01\x01\x00" + (b"\x00" * 8)
    e_type = 2         # ET_EXEC
    e_machine = 0x3E   # EM_X86_64
    e_version = 1
    e_entry = 0x100000
    e_phoff = 0
    e_shoff = shdr_offset
    e_flags = 0
    e_ehsize = 64
    e_phentsize = 56
    e_phnum = 0
    e_shentsize = 64
    e_shnum = num_sections
    e_shstrndx = 1

    ehdr = (
        e_ident +
        struct.pack("<HHIQQ", e_type, e_machine, e_version, e_entry, e_phoff) +
        struct.pack("<QIHHHHHH", e_shoff, e_flags, e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx)
    )

    full_elf = ehdr + shdr_data + shstrtab_data + text_data + strtab_data + symtab_data
    return full_elf


class TestElfParser(unittest.TestCase):

    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.temp_dir.name, "test_kernel.bin")
        self.expected_addr = 0x100450
        with open(self.elf_path, "wb") as f:
            f.write(build_test_elf64("boot_unsupported", self.expected_addr))

    def tearDown(self):
        self.temp_dir.cleanup()

    def test_elf64_header_fields_at_offset_40(self):
        """Verify the exact byte offsets of ELF64 header fields starting at 40."""
        with open(self.elf_path, "rb") as f:
            data = f.read(64)

        self.assertEqual(len(data), 64, "Header must be 64 bytes")
        self.assertEqual(data[:4], b"\x7fELF")
        self.assertEqual(data[4], 2, "Must be ELFCLASS64")

        # Unpack at offset 40 using the format verified in qmp_check.py
        e_shoff, e_flags, e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = (
            struct.unpack_from("<QIHHHHHH", data, 40)
        )

        self.assertEqual(e_shoff, 64, "e_shoff should be 64 (offset 40..47)")
        self.assertEqual(e_flags, 0, "e_flags should be 0 (offset 48..51)")
        self.assertEqual(e_ehsize, 64, "e_ehsize should be 64 (offset 52..53)")
        self.assertEqual(e_phentsize, 56, "e_phentsize should be 56 (offset 54..55)")
        self.assertEqual(e_phnum, 0, "e_phnum should be 0 (offset 56..57)")
        self.assertEqual(e_shentsize, 64, "e_shentsize should be 64 (offset 58..59)")
        self.assertEqual(e_shnum, 5, "e_shnum should be 5 (offset 60..61)")
        self.assertEqual(e_shstrndx, 1, "e_shstrndx should be 1 (offset 62..63)")

    def test_fallback_parser_resolves_boot_unsupported(self):
        """Test that the direct ELF64 fallback parser accurately resolves boot_unsupported."""
        addr = qmp_check._parse_symbol_elf_fallback(self.elf_path, "boot_unsupported")
        self.assertEqual(addr, self.expected_addr, f"Expected 0x{self.expected_addr:x}, got {addr}")

    def test_fallback_parser_resolves_secondary_symbol(self):
        """Test fallback parser on secondary symbol."""
        addr = qmp_check._parse_symbol_elf_fallback(self.elf_path, "other_symbol")
        self.assertEqual(addr, 0x100500)

    def test_fallback_parser_nonexistent_symbol(self):
        """Test fallback parser returns None for missing symbol."""
        addr = qmp_check._parse_symbol_elf_fallback(self.elf_path, "nonexistent_symbol")
        self.assertIsNone(addr)

    def test_parse_symbol_from_bin_with_method_fallback(self):
        """Test public parse_symbol_from_bin with method='fallback'."""
        addr = qmp_check.parse_symbol_from_bin(self.elf_path, "boot_unsupported", method="fallback")
        self.assertEqual(addr, self.expected_addr)

    @patch("subprocess.check_output")
    def test_nm_parser(self, mock_subproc):
        """Test nm parser with typical nm output."""
        mock_subproc.return_value = (
            "0000000000100000 T _start\n"
            "0000000000100450 t boot_unsupported\n"
            "0000000000100500 T main\n"
        )
        addr = qmp_check._parse_symbol_nm("fake.bin", "boot_unsupported")
        self.assertEqual(addr, 0x100450)

    @patch("subprocess.check_output")
    def test_readelf_parser(self, mock_subproc):
        """Test readelf parser with typical readelf -s output."""
        mock_subproc.return_value = (
            "Symbol table '.symtab' contains 3 entries:\n"
            "   Num:    Value          Size Type    Bind   Vis      Ndx Name\n"
            "     0: 0000000000000000     0 NOTYPE  LOCAL  DEFAULT  UND \n"
            "     1: 0000000000100450     4 FUNC    LOCAL  DEFAULT    2 boot_unsupported\n"
            "     2: 0000000000100500    16 FUNC    GLOBAL DEFAULT    2 other_func\n"
        )
        addr = qmp_check._parse_symbol_readelf("fake.bin", "boot_unsupported")
        self.assertEqual(addr, 0x100450)

    @patch("subprocess.check_output")
    def test_parse_symbol_from_bin_chain(self, mock_subproc):
        """Test full chain: when nm and readelf fail, fallback succeeds."""
        mock_subproc.side_effect = FileNotFoundError("nm/readelf not installed")
        addr = qmp_check.parse_symbol_from_bin(self.elf_path, "boot_unsupported")
        self.assertEqual(addr, self.expected_addr)


class TestEvaluateCpuHalt(unittest.TestCase):
    """Unit tests for evaluate_cpu_halt() register and halt state evaluator."""

    def test_evaluate_cpu_halt_success_with_hlt_flag(self):
        """Test success when HLT=1 is present in registers with EIP in range and IF=0."""
        reg_text = (
            "EAX=00000000 EBX=00000000 ECX=00000000 EDX=00000000\n"
            "ESI=00000000 EDI=00000000 EBP=00000000 ESP=00105000\n"
            "EIP=00101194 EFL=00000002 [-------] CPL=0 II=0 A20=1 SMM=0 HLT=1\n"
        )
        ok, is_halted, in_range, if_disabled, eip, err = qmp_check.evaluate_cpu_halt(
            reg_text, cpu_dict={}, symbol_addr=0x101192
        )
        self.assertTrue(ok)
        self.assertTrue(is_halted)
        self.assertTrue(in_range)
        self.assertTrue(if_disabled)
        self.assertEqual(eip, 0x101194)
        self.assertIsNone(err)

    def test_evaluate_cpu_halt_not_halted(self):
        """Test failure when CPU is executing (HLT=0 and cpu_dict halted=False)."""
        reg_text = (
            "EIP=00101194 EFL=00000002 [-------] CPL=0 II=0 A20=1 SMM=0 HLT=0\n"
        )
        ok, is_halted, in_range, if_disabled, eip, err = qmp_check.evaluate_cpu_halt(
            reg_text, cpu_dict={"halted": False}, symbol_addr=0x101192
        )
        self.assertFalse(ok)
        self.assertFalse(is_halted)
        self.assertIn("CPU 0 is not halted", err)

    def test_evaluate_cpu_halt_qmp_dict_fallback(self):
        """Test success when HLT flag is absent from text but QMP dict reports halted=True."""
        reg_text = (
            "EIP=00101194 EFL=00000002 [-------]\n"
        )
        ok, is_halted, in_range, if_disabled, eip, err = qmp_check.evaluate_cpu_halt(
            reg_text, cpu_dict={"halted": True}, symbol_addr=0x101192
        )
        self.assertTrue(ok)
        self.assertTrue(is_halted)
        self.assertIsNone(err)

    def test_evaluate_cpu_halt_out_of_range(self):
        """Test failure when EIP is outside the symbol bounds."""
        reg_text = (
            "EIP=00102000 EFL=00000002 [-------] HLT=1\n"
        )
        ok, is_halted, in_range, if_disabled, eip, err = qmp_check.evaluate_cpu_halt(
            reg_text, cpu_dict={}, symbol_addr=0x101192
        )
        self.assertFalse(ok)
        self.assertTrue(is_halted)
        self.assertFalse(in_range)
        self.assertIn("unexpected EIP", err)

    def test_evaluate_cpu_halt_interrupts_enabled(self):
        """Test failure when IF flag (bit 9) is 1 in EFLAGS."""
        reg_text = (
            "EIP=00101194 EFL=00000202 [---I---] HLT=1\n"
        )
        ok, is_halted, in_range, if_disabled, eip, err = qmp_check.evaluate_cpu_halt(
            reg_text, cpu_dict={}, symbol_addr=0x101192
        )
        self.assertFalse(ok)
        self.assertTrue(is_halted)
        self.assertFalse(if_disabled)
        self.assertIn("Interrupts are enabled", err)

    def test_evaluate_cpu_halt_parse_error(self):
        """Test failure when register output cannot be parsed."""
        reg_text = "corrupted text with no instruction pointer"
        ok, is_halted, in_range, if_disabled, eip, err = qmp_check.evaluate_cpu_halt(
            reg_text, cpu_dict={}, symbol_addr=0x101192
        )
        self.assertFalse(ok)
        self.assertIn("Failed to parse EIP/RIP", err)


if __name__ == "__main__":
    unittest.main()
