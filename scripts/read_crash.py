"""Gives the places of a crash report their names, for a report of an installed editor.

    python scripts/read_crash.py <crash.txt> <folder of the .pdb files of that version>

"nexteditor + 0x1A2B3C" becomes "next::CodeEditor::Draw  (editor_code.cpp:104)". The files are in the zip NextEditor-<version>-symbols
of the same release: docs/specs/release.md.
"""
import ctypes
from ctypes import wintypes
from pathlib import Path
import re
import sys

BASE, STEP = 0x140000000, 0x10000000  # where each program is put, so that none lies over another
OPTIONS = 0x2 | 0x10  # names without their decoration, and the lines
LONGEST = 1024


class Symbol(ctypes.Structure):
    _fields_ = [("size", wintypes.ULONG), ("type", wintypes.ULONG), ("reserved", ctypes.c_uint64 * 2), ("index", wintypes.ULONG), ("length", wintypes.ULONG), ("base", ctypes.c_uint64),
                ("flags", wintypes.ULONG), ("value", ctypes.c_uint64), ("address", ctypes.c_uint64), ("register", wintypes.ULONG), ("scope", wintypes.ULONG), ("tag", wintypes.ULONG),
                ("name_length", wintypes.ULONG), ("longest", wintypes.ULONG), ("name", ctypes.c_wchar * LONGEST)]


class Line(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("key", ctypes.c_void_p), ("number", wintypes.DWORD), ("file", wintypes.LPWSTR), ("address", ctypes.c_uint64)]


class Names:
    def __init__(self, folder):
        self.help, self.process, self.bases = ctypes.WinDLL("dbghelp", use_last_error=True), ctypes.c_void_p(1), {}
        self.help.SymLoadModuleExW.restype = ctypes.c_uint64
        self.help.SymLoadModuleExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_uint64, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
        self.help.SymFromAddrW.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_void_p]
        self.help.SymGetLineFromAddrW64.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_void_p]
        self.help.SymSetOptions(OPTIONS)
        if not self.help.SymInitializeW(self.process, None, False):
            raise ctypes.WinError(ctypes.get_last_error())
        for number, file in enumerate(sorted(folder.glob("*.pdb"))):
            if base := self.help.SymLoadModuleExW(self.process, None, str(file), file.stem, BASE + number * STEP, STEP, None, 0):
                self.bases[file.stem] = base

    def of(self, program, offset):
        """None when the program has no .pdb here, or nothing in it is at this place."""
        symbol, line, away = Symbol(longest=LONGEST), Line(size=ctypes.sizeof(Line)), ctypes.c_uint64()
        symbol.size = Symbol.name.offset + 4  # what Windows takes for its size: one letter, and the end of the last number
        address = self.bases.get(program, 0) + offset
        if program not in self.bases or not self.help.SymFromAddrW(self.process, address, ctypes.byref(away), ctypes.byref(symbol)):
            return None
        if not self.help.SymGetLineFromAddrW64(self.process, address, ctypes.byref(away), ctypes.byref(line)):
            return f"{symbol.name}  ({program})"
        return f"{symbol.name}  ({Path(line.file).name}:{line.number})"


def named(text, names):
    return re.sub(r"\b(next\w+) \+ 0x([0-9A-F]+)", lambda found: names.of(found[1], int(found[2], 16)) or found[0], text)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    report, folder = Path(sys.argv[1]), Path(sys.argv[2])
    names = Names(folder)
    if not names.bases:
        sys.exit(f"{folder} has no .pdb file that Windows can read")
    print(named(report.read_text(encoding="utf-8"), names))


if __name__ == "__main__":
    main()
