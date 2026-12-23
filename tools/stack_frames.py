"""Stack used by each function of a build, from the x64 unwind tables.

usage: stack_frames.py <exe> [how many] [--limit BYTES]

A generated function that grows a huge frame overflows the game thread after a few
nested calls, and only in the scene that nests them. It is also the sign that MSVC gave
up optimizing the function (/d2OptimizeHugeFunctions). --limit fails (exit 1) when a
game function's frame is larger; tools/run_regressions.py checks it on every run.
"""
import argparse
import re
import struct
import sys
from pathlib import Path

GAME = re.compile(r'(?:FUN|orochi|zzz|entry|func)_\w*0x[0-9a-f]+')


def frames(path):
    data = path.read_bytes()
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    sections, optional = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    table = pe + 24 + optional
    ranges = []
    for i in range(sections):
        size, rva, raw_size, raw = struct.unpack_from('<IIII', data, table + i * 40 + 8)
        ranges.append((rva, max(size, raw_size), raw))

    def at(rva):
        for start, size, raw in ranges:
            if start <= rva < start + size:
                return rva - start + raw
        raise ValueError(hex(rva))

    directory = pe + 24 + 112 + 3 * 8  # exception table
    rva, size = struct.unpack_from('<II', data, directory)
    begin = at(rva)
    for entry in range(begin, begin + size, 12):
        start, _, unwind = struct.unpack_from('<III', data, entry)
        if start == 0:
            continue
        info = at(unwind)
        flags, codes = data[info] >> 3, data[info + 2]
        if flags & 4:  # continuation of another function
            continue
        total, i = 8, 0
        while i < codes:
            code = data[info + 4 + i * 2 + 1]
            op, value = code & 15, code >> 4
            if op == 0:
                total += 8
                i += 1
            elif op == 1:
                if value == 0:
                    total += struct.unpack_from('<H', data, info + 4 + i * 2 + 2)[0] * 8
                    i += 2
                else:
                    total += struct.unpack_from('<I', data, info + 4 + i * 2 + 2)[0]
                    i += 3
            elif op == 2:
                total += value * 8 + 8
                i += 1
            elif op in (3, 10):
                i += 1
            elif op in (4, 8):
                i += 2
            elif op in (5, 9):
                i += 3
            else:
                i += 1
        yield total, start


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('exe', type=Path)
    parser.add_argument('count', type=int, nargs='?', default=12)
    parser.add_argument('--limit', type=int)
    options = parser.parse_args()
    found = sorted(frames(options.exe), reverse=True)
    print(f'{options.exe.name}: {len(found)} functions; over 8 KB: {sum(f[0] > 8192 for f in found)}, '
          f'over 32 KB: {sum(f[0] > 32768 for f in found)}, over 128 KB: {sum(f[0] > 131072 for f in found)}')
    try:
        from crash_symbols import Symbols
        resolve = Symbols(str(options.exe)).resolve
    except Exception:  # no .pdb next to the build
        def resolve(_):
            return ''
    for size, rva in found[:options.count]:
        print(f'{size:9,d} bytes  +0x{rva:x}  {(resolve(rva) or [""])[0] or ""}')
    if options.limit:
        over = [(size, (resolve(rva) or [''])[0] or '') for size, rva in found if size > options.limit]
        game = [f'{name.split("+")[0]} ({size:,} bytes)' for size, name in over if GAME.match(name)]
        if game:
            print(f'FAIL: {len(game)} game functions over {options.limit:,} bytes: {", ".join(game[:5])}')
            return 1
        print(f'PASS: no game function over {options.limit:,} bytes')
    return 0


sys.exit(main())
