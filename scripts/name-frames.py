"""Names the Roadie frames in an OBS crash report (#428).

    python scripts/name-frames.py <report.txt> [--version 1.1.5] [--symbols <folder>]

OBS has no symbols for our DLLs, so a report shows `roadie-signal-core.dll!0x7ffe26adecbd`. This
reads the connector version from the report ("Roadie connector at crash: ..."), takes each Roadie
DLL's base address from the report's loaded-modules list, and names every Roadie frame from the
PDB release.mjs kept in the main checkout's build/symbols/v<version>/. When the list was cut off,
the base is inferred: Windows loads a DLL on a 64 KB boundary, and only one such base puts every
return address of that DLL just after a call instruction. Windows only (dbghelp). Reads nothing
but the report and the symbols.
"""
import argparse
import ctypes
import os
import pathlib
import re
import struct
import subprocess
import sys
from ctypes import wintypes

DLLS = ('roadie-signal-core.dll', 'roadie-signal.dll')
MAX_NAME = 1024


class SymbolInfo(ctypes.Structure):
    _fields_ = [('SizeOfStruct', wintypes.ULONG), ('TypeIndex', wintypes.ULONG), ('Reserved', ctypes.c_ulonglong * 2),
                ('Index', wintypes.ULONG), ('Size', wintypes.ULONG), ('ModBase', ctypes.c_ulonglong),
                ('Flags', wintypes.ULONG), ('Value', ctypes.c_ulonglong), ('Address', ctypes.c_ulonglong),
                ('Register', wintypes.ULONG), ('Scope', wintypes.ULONG), ('Tag', wintypes.ULONG),
                ('NameLen', wintypes.ULONG), ('MaxNameLen', wintypes.ULONG), ('Name', ctypes.c_char * MAX_NAME)]


class Line64(ctypes.Structure):
    _fields_ = [('SizeOfStruct', wintypes.DWORD), ('Key', ctypes.c_void_p), ('LineNumber', wintypes.DWORD),
                ('FileName', ctypes.c_char_p), ('Address', ctypes.c_ulonglong)]


def main_checkout():
    here = pathlib.Path(__file__).resolve().parents[1]
    common = subprocess.run(['git', '-C', str(here), 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                            capture_output=True, text=True, check=True).stdout.strip()
    return pathlib.Path(common).parent


def image(path):
    """(size of image, rva -> byte reader) for a PE file."""
    data = path.read_bytes()
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    count = struct.unpack_from('<H', data, pe + 6)[0]
    optional = pe + 24
    size = struct.unpack_from('<I', data, optional + 56)[0]
    table = optional + struct.unpack_from('<H', data, pe + 20)[0]
    sections = []
    for i in range(count):
        vsize, va, raw_size, raw = struct.unpack_from('<IIII', data, table + i * 40 + 8)
        sections.append((va, min(vsize, raw_size), raw))

    def read(rva, length):
        for va, span, raw in sections:
            if va <= rva and rva + length <= va + span:
                return data[raw + rva - va:raw + rva - va + length]
        return b''
    return size, read


def after_call(read, rva):
    """True when the bytes before rva end in an x64 call instruction."""
    before = read(rva - 7, 7) if rva >= 7 else b''
    if len(before) < 7:
        return False
    if before[-5] == 0xE8:  # call rel32
        return True
    if before[-6] == 0xFF and (before[-5] & 0x38) == 0x10:  # call [rip+disp32] / [reg+disp32]
        return True
    if before[-7] in (0x41, 0x48, 0x49) and before[-6] == 0xFF and (before[-5] & 0x38) == 0x10:
        return True
    for width in (2, 3, 4):  # call reg / [reg] / [reg+disp8], with or without REX
        op = before[-width:]
        start = 1 if op[0] in range(0x40, 0x50) else 0
        if len(op) > start + 1 and op[start] == 0xFF and (op[start + 1] & 0x38) == 0x10:
            return True
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('report', type=pathlib.Path)
    parser.add_argument('--version', help='connector version, when the report does not say')
    parser.add_argument('--symbols', type=pathlib.Path, help='folder holding the DLLs and PDBs')
    args = parser.parse_args()
    text = args.report.read_text(encoding='utf-8', errors='replace')
    found = re.search(r'Roadie connector at crash: (\d+\.\d+\.\d+)', text)
    version = args.version or (found[1] if found else None)
    if not version:
        sys.exit('The report does not name the connector version; pass --version.')
    symbols = args.symbols or main_checkout() / 'build' / 'symbols' / f'v{version}'
    if not symbols.is_dir():
        sys.exit(f'No symbols for {version} at {symbols}.')

    frames = [(m[1], int(m[2], 16)) for m in re.finditer(r'(' + '|'.join(map(re.escape, DLLS)) + r')!0x([0-9a-fA-F]+)', text)]
    if not frames:
        sys.exit('The report has no Roadie frames.')

    dbg = ctypes.WinDLL('dbghelp.dll')
    dbg.SymInitialize.argtypes = [ctypes.c_void_p, ctypes.c_char_p, wintypes.BOOL]
    dbg.SymLoadModuleEx.restype = ctypes.c_ulonglong
    dbg.SymLoadModuleEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p,
                                    ctypes.c_ulonglong, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
    process = ctypes.c_void_p(0x524F4144)
    dbg.SymSetOptions(0x2 | 0x10)  # SYMOPT_UNDNAME | SYMOPT_LOAD_LINES
    if not dbg.SymInitialize(process, str(symbols).encode(), False):
        sys.exit('dbghelp did not start.')

    bases = {}
    for dll in sorted({dll for dll, _ in frames}):
        path = symbols / dll
        if not path.exists():
            print(f'{dll}: not in {symbols}')
            continue
        size, read = image(path)
        listed = re.search(r'([0-9A-Fa-f]{16})-[0-9A-Fa-f]{16} [^\r\n]*\\' + re.escape(dll), text)
        how = 'listed'
        if listed:
            base = int(listed[1], 16)
        else:
            addresses = [a for d, a in frames if d == dll]
            top = min(addresses) & ~0xFFFF
            fits = [b for b in range(top, top - size, -0x10000)
                    if all(0 < a - b < size and after_call(read, a - b) for a in addresses)]
            if len(fits) != 1:
                print(f'{dll}: base not listed and {len(fits)} bases fit; pass a report with its module list')
                continue
            base, how = fits[0], 'inferred'
        dbg.SymLoadModuleEx(process, None, str(path).encode(), None, base, size, None, 0)
        bases[dll] = (base, how)

    for dll, address in frames:
        if dll not in bases:
            continue
        base, how = bases[dll]
        info = SymbolInfo()
        info.SizeOfStruct = 88  # the fixed part, as dbghelp expects
        info.MaxNameLen = MAX_NAME
        displacement = ctypes.c_ulonglong(0)
        name = '?'
        if dbg.SymFromAddr(process, ctypes.c_ulonglong(address), ctypes.byref(displacement), ctypes.byref(info)):
            name = f'{info.Name.decode()}+{displacement.value:#x}'
        source = Line64()
        source.SizeOfStruct = ctypes.sizeof(Line64)
        offset = wintypes.DWORD(0)
        where = ''
        # A return address follows its call; the line of the byte before it is the call's.
        if dbg.SymGetLineFromAddr64(process, ctypes.c_ulonglong(address - 1), ctypes.byref(offset), ctypes.byref(source)):
            where = f' ({os.path.basename(source.FileName.decode())}:{source.LineNumber})'
        print(f'{dll}!{address:#x} rva {address - base:#x}: {name}{where} [base {how}]')


if __name__ == '__main__':
    main()
