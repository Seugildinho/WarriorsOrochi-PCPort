"""Instruction-level differences between USA and European functions whose bodies changed.

Uses local/eu-staging/address_map.json (tools/region_map.py build). For each changed
function the European body runs from its proven start to the next function's start.
The two bodies are aligned with difflib on relocation-masked words; every differing
instruction is listed and classified, e.g. a 60.0 float constant that became 50.0.

    python tools/region_diff.py                 # summary + local/eu-staging/changed_functions.txt
    python tools/region_diff.py 0x101c30        # one function in detail
"""
from pathlib import Path
import argparse, collections, difflib, json, struct, sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import region_map as rm

REPORT = rm.STAGING / 'changed_functions.txt'
FLOATS = {0x4270: '60.0', 0x4248: '50.0', 0x41F0: '30.0', 0x41C8: '25.0', 0x3C88: '1/60', 0x3CA3: '1/50',
          0x3D08: '1/30', 0x3D23: '1/25', 0x4120: '10.0', 0x3F80: '1.0', 0x3F99: '1.2', 0x3F4C: '0.8',
          0x3F55: '0.8333'}


def disasm(w):
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; imm = w & 0xFFFF
    R = ['zero', 'at', 'v0', 'v1', 'a0', 'a1', 'a2', 'a3', 't0', 't1', 't2', 't3', 't4', 't5', 't6', 't7',
         's0', 's1', 's2', 's3', 's4', 's5', 's6', 's7', 't8', 't9', 'k0', 'k1', 'gp', 'sp', 'fp', 'ra']
    if w == 0: return 'nop'
    if op == 3: return 'jal %#x' % ((w & 0x3FFFFFF) << 2)
    if op == 2: return 'j %#x' % ((w & 0x3FFFFFF) << 2)
    if op == 0x0F:
        f = FLOATS.get(imm)
        return 'lui %s,%#x%s' % (R[rt], imm, ' (%s)' % f if f else '')
    names = {0x09: 'addiu', 0x0D: 'ori', 0x0C: 'andi', 0x0A: 'slti', 0x0B: 'sltiu', 0x23: 'lw', 0x2B: 'sw',
             0x24: 'lbu', 0x20: 'lb', 0x25: 'lhu', 0x21: 'lh', 0x28: 'sb', 0x29: 'sh', 0x31: 'lwc1', 0x39: 'swc1',
             0x37: 'ld', 0x3F: 'sd', 0x1E: 'lq', 0x1F: 'sq', 0x04: 'beq', 0x05: 'bne'}
    if op in names:
        return '%s %s,%s,%d' % (names[op], R[rt], R[rs], rm.sext(imm))
    return '%08x' % w


def classify(a, b):
    """Why two corresponding (non-similar) instructions differ."""
    oa, ob = a >> 26, b >> 26
    if oa == ob == 0x0F and (FLOATS.get(a & 0xFFFF), FLOATS.get(b & 0xFFFF)) != (None, None):
        return 'float %s -> %s' % (FLOATS.get(a & 0xFFFF, hex(a & 0xFFFF)), FLOATS.get(b & 0xFFFF, hex(b & 0xFFFF)))
    if oa == ob and oa in (0x09, 0x0D, 0x0A, 0x0B, 0x0C) and (a & 0xFFFF0000) == (b & 0xFFFF0000):
        return 'constant %d -> %d' % (rm.sext(a & 0xFFFF), rm.sext(b & 0xFFFF))
    if oa == ob and oa in (0x04, 0x05, 0x01, 0x14, 0x15) and (a & 0xFFFF0000) == (b & 0xFFFF0000):
        return 'branch offset'
    return 'other'


def bodies(m, module='main'):
    mod = m.modules[module]
    funcs = sorted(mod.functions.items(), key=lambda kv: kv[1][0])
    eu_starts = sorted(t for (_, (s, e, t, c)) in funcs if t is not None)
    for name, (s, e, t, changed) in funcs:
        if not changed:
            continue
        if t is None:
            yield name, s, e, None, None
            continue
        import bisect
        i = bisect.bisect_right(eu_starts, t)
        nxt = eu_starts[i] if i < len(eu_starts) else None
        yield name, s, e, t, nxt


def align(us_words, eu_words):
    sm = difflib.SequenceMatcher(None, [rm.norm(w) for w in us_words], [rm.norm(w) for w in eu_words], autojunk=False)
    return sm.get_opcodes()


def describe(us, eu, name, s, e, t, nxt, out, detail=False):
    ua = us.span(s, e)
    # The European body may be followed by alignment padding before the next function.
    span_end = nxt if nxt is not None else t + (e - s)
    ea = eu.span(t, span_end)
    while len(ea) > len(ua) and ea and ea[-1] == 0:
        ea = ea[:-1]
    counts = collections.Counter()
    lines = []
    for tag, i1, i2, j1, j2 in align(ua, ea):
        if tag == 'equal':
            for k in range(i2 - i1):
                a, b = ua[i1 + k], ea[j1 + k]
                if not rm.word_similar(a, b):
                    why = classify(a, b)
                    counts[why.split(' ')[0] if not why.startswith('float') else why] += 1
                    lines.append('  %08x %-32s | %08x %-32s %s' % (s + 4 * (i1 + k), disasm(a), t + 4 * (j1 + k), disasm(b), why))
            continue
        if tag == 'replace' and i2 - i1 == j2 - j1:
            for k in range(i2 - i1):
                a, b = ua[i1 + k], ea[j1 + k]
                if rm.word_similar(a, b):
                    continue
                why = classify(a, b)
                counts[why.split(' ')[0] if not why.startswith('float') else why] += 1
                lines.append('  %08x %-32s | %08x %-32s %s' % (s + 4 * (i1 + k), disasm(a), t + 4 * (j1 + k), disasm(b), why))
            continue
        counts[tag] += max(i2 - i1, j2 - j1)
        for k in range(max(i2 - i1, j2 - j1)):
            a = ua[i1 + k] if i1 + k < i2 else None
            b = ea[j1 + k] if j1 + k < j2 else None
            lines.append('  %8s %-32s | %8s %-32s %s' % (
                '%08x' % (s + 4 * (i1 + k)) if a is not None else '', disasm(a) if a is not None else '',
                '%08x' % (t + 4 * (j1 + k)) if b is not None else '', disasm(b) if b is not None else '', tag))
    out.write('%s US %#x..%#x (%d words)  EU %#x (%d words)  %s\n' % (
        name, s, e, len(ua), t, len(ea), dict(counts)))
    for line in lines[:400 if detail else 60]:
        out.write(line + '\n')
    return counts


def main():
    p = argparse.ArgumentParser()
    p.add_argument('functions', nargs='*')
    p.add_argument('--module', default='main')
    a = p.parse_args()
    m = rm.AddressMap()
    us = rm.Image.from_elf(rm.PORT / 'local/SLUS_216.62')
    eu = rm.Image.from_elf(rm.STAGING / 'eu/SLES_548.75')
    if a.module != 'main':
        rec = m.data['modules'][a.module]
        us = rm.Image.from_overlay(rm.read_overlay(rm.US_ISO, int(rec['us_iso_offset'], 16), rec['us_bytes']))
        eu = rm.Image.from_overlay(rm.read_overlay(rm.EU_ISO, int(rec['eu_iso_offset'], 16), rec['eu_bytes']))
    wanted = {int(x, 0) for x in a.functions}
    total = collections.Counter()
    unknown = []
    out = sys.stdout if wanted else REPORT.open('w', encoding='utf8')
    for name, s, e, t, nxt in bodies(m, a.module):
        if wanted and s not in wanted:
            continue
        if t is None:
            unknown.append((name, s, e)); continue
        total.update(describe(us, eu, name, s, e, t, nxt, out, bool(wanted)))
    if not wanted:
        out.close()
        print('totals', dict(total))
        print('changed functions without a proven European start:', len(unknown))
        for n, s, e in unknown[:30]:
            print('   %s %#x..%#x (%d bytes)' % (n, s, e, e - s))
        print('details in', REPORT)


if __name__ == '__main__':
    main()
