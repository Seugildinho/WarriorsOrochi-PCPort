"""Check that every translated SQRT.S reads the register the EE reads.

The EE encodes sqrt.s fd, ft; the recompiler read fs (always 0) until patch 0097. In nine
places of the game that is another register: the distance to a sound came out below 1, so
waterfalls and rocks played at full volume from anywhere on the map.
"""
from pathlib import Path
import re, sys

PORT = Path(__file__).resolve().parents[1]
WORD = re.compile(rb'// 0x([0-9a-f]+): 0x(46[0-9a-f]{6})\b')
CALL = re.compile(rb'ctx->f\[(\d+)\] = FPU_SQRT_S\(ctx->f\[(\d+)\]\)')

def main():
    seen, wrong = 0, []
    for source in (PORT/'generated').glob('*.cpp'):
        data = source.read_bytes()
        if b'FPU_SQRT_S(' not in data:
            continue
        words = [(m.start(), m.group(1).decode(), int(m.group(2), 16)) for m in WORD.finditer(data)]
        for call in CALL.finditer(data):
            _, address, word = max(w for w in words if w[0] < call.start())
            seen += 1
            if (word & 0x3F, word >> 6 & 31, word >> 16 & 31) != (4, int(call.group(1)), int(call.group(2))):
                wrong.append(f'0x{address} in {source.name}')
    print(f'{seen} square roots, {len(wrong)} reading the wrong register', *wrong, sep='\n')
    return 0 if seen and not wrong else 1

if __name__ == '__main__':
    raise SystemExit(main())
