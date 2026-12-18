"""Turn a crash report of the port into functions and source lines.

When the port crashes it writes data/crash-<date>.txt (and .dmp, -ee.bin). Its
call stack lists "WarriorsOrochi.exe+0x..." offsets; this tool resolves them with
the build's WarriorsOrochi.pdb (build-tools/ps2xRuntime/Release) through the
Windows dbghelp library, and points generated functions (FUN_<address>) back to
the PS2 address, so a breakpoint can go on that line in Visual Studio.

    python tools/crash_symbols.py "Warriors Orochi/data/crash-20261217-225958.txt"
    python tools/crash_symbols.py <crash.txt> --exe <WarriorsOrochi.exe of that build>

The offsets only make sense for the exact build that crashed: resolve them with
the same WarriorsOrochi.exe/.pdb (the tool warns when the PE timestamp differs).
"""
from pathlib import Path
import argparse, ctypes, re, struct, sys
from ctypes import wintypes

PORT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = PORT / 'build-tools/ps2xRuntime/Release/WarriorsOrochi.exe'
FRAME = re.compile(r'(#\d+\s+)?([\w.-]+\.(?:exe|dll))\+0x([0-9a-fA-F]+)')
BASE = 0x10000000  # any free address: symbols are looked up by module base + offset

SYMOPT_UNDNAME, SYMOPT_DEFERRED_LOADS, SYMOPT_LOAD_LINES = 0x2, 0x4, 0x10


class SYMBOL_INFOW(ctypes.Structure):
    _fields_ = [('SizeOfStruct', wintypes.ULONG), ('TypeIndex', wintypes.ULONG), ('Reserved', ctypes.c_uint64 * 2),
                ('Index', wintypes.ULONG), ('Size', wintypes.ULONG), ('ModBase', ctypes.c_uint64),
                ('Flags', wintypes.ULONG), ('Value', ctypes.c_uint64), ('Address', ctypes.c_uint64),
                ('Register', wintypes.ULONG), ('Scope', wintypes.ULONG), ('Tag', wintypes.ULONG),
                ('NameLen', wintypes.ULONG), ('MaxNameLen', wintypes.ULONG), ('Name', wintypes.WCHAR * 1024)]


class IMAGEHLP_LINEW64(ctypes.Structure):
    _fields_ = [('SizeOfStruct', wintypes.DWORD), ('Key', ctypes.c_void_p), ('LineNumber', wintypes.DWORD),
                ('FileName', wintypes.LPWSTR), ('Address', ctypes.c_uint64)]


def pe_timestamp(path):
    data = Path(path).read_bytes()[:4096]
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    return struct.unpack_from('<I', data, pe + 8)[0]


class Symbols:
    def __init__(self, exe):
        self.dbg = ctypes.WinDLL('dbghelp.dll')
        self.process = wintypes.HANDLE(0x0BAD)  # a pseudo id: nothing is attached
        self.dbg.SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES)  # deferred loads never load the PDB here
        self.dbg.SymInitializeW.argtypes = [wintypes.HANDLE, wintypes.LPCWSTR, wintypes.BOOL]
        if not self.dbg.SymInitializeW(self.process, str(Path(exe).parent), False):
            raise SystemExit('dbghelp: SymInitialize failed')
        self.dbg.SymLoadModuleExW.restype = ctypes.c_uint64
        self.dbg.SymLoadModuleExW.argtypes = [wintypes.HANDLE, wintypes.HANDLE, wintypes.LPCWSTR, wintypes.LPCWSTR,
                                              ctypes.c_uint64, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
        if not self.dbg.SymLoadModuleExW(self.process, None, str(exe), None, BASE, 0, None, 0):
            raise SystemExit(f'dbghelp: could not load {exe}')
        self.dbg.SymFromAddrW.argtypes = [wintypes.HANDLE, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64),
                                          ctypes.POINTER(SYMBOL_INFOW)]
        self.dbg.SymGetLineFromAddrW64.argtypes = [wintypes.HANDLE, ctypes.c_uint64, ctypes.POINTER(wintypes.DWORD),
                                                   ctypes.POINTER(IMAGEHLP_LINEW64)]

    def resolve(self, offset):
        address = BASE + offset
        symbol = SYMBOL_INFOW(SizeOfStruct=88, MaxNameLen=1024)  # sizeof(SYMBOL_INFOW) in C
        displacement = ctypes.c_uint64()
        name = None
        if self.dbg.SymFromAddrW(self.process, address, ctypes.byref(displacement), ctypes.byref(symbol)):
            name = f'{symbol.Name}+0x{displacement.value:x}'
        line = IMAGEHLP_LINEW64(SizeOfStruct=ctypes.sizeof(IMAGEHLP_LINEW64))
        column = wintypes.DWORD()
        where = None
        if self.dbg.SymGetLineFromAddrW64(self.process, address, ctypes.byref(column), ctypes.byref(line)):
            where = f'{line.FileName}:{line.LineNumber}'
        return name, where


def guest_hint(name):
    """Generated functions carry the PS2 address in their name."""
    match = re.search(r'(?:FUN|entry|func)_([0-9a-fA-F]{6,8})', name or '')
    return f'  (PS2 0x{int(match.group(1), 16):08x})' if match else ''


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('report', type=Path, help='data/crash-<date>.txt (or port.log)')
    parser.add_argument('--exe', type=Path, default=DEFAULT_EXE, help='WarriorsOrochi.exe of the build that crashed')
    parser.add_argument('--crashed-exe', type=Path, help='the .exe that crashed, to compare build timestamps')
    args = parser.parse_args()
    if not args.exe.exists() or not args.exe.with_suffix('.pdb').exists():
        sys.exit(f'{args.exe} and its .pdb are needed (build the Release target ps2EntryRunner)')
    if args.crashed_exe and pe_timestamp(args.crashed_exe) != pe_timestamp(args.exe):
        print('aviso: o .exe que caiu e o informado em --exe sao de builds diferentes; as linhas podem estar erradas')
    symbols = Symbols(args.exe)
    module = args.exe.name.lower()
    for raw in args.report.read_text(encoding='utf8', errors='replace').splitlines():
        match = FRAME.search(raw)
        if not match or match.group(2).lower() != module:
            print(raw)
            continue
        name, where = symbols.resolve(int(match.group(3), 16))
        detail = ' '.join(part for part in (name, f'[{where}]' if where else None) if part) or '(sem simbolo)'
        print(f'{raw}  ->  {detail}{guest_hint(name)}')


if __name__ == '__main__':
    main()
