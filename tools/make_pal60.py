"""60 Hz for the European executable: immediate patches that restore the USA (NTSC) values.

The European build differs from the USA one in its PAL adaptations: video mode 3 instead of 2,
512-line heights and offsets, frame counts scaled by 5/6, 50 Hz float constants, a 1.2 speed
factor, and blocks that convert counts read from the data files to 50 Hz (floor(50x/60)).
Every one of those is an immediate of an otherwise identical instruction, or a LUI/ORI pair:

- Aligned instruction pairs (USA vs Europe, same opcode and registers) whose immediate differs:
  the European instruction gets the USA immediate.
- LUI pairs whose upper half moved by more than a data relocation (|delta| > 1): float or
  large constants (60.0 -> 50.0); restored with their ORI low half when there is one.
- Conversion blocks inserted in Europe (no USA counterpart): their divide-by-60 magic
  0x88888889 becomes the divide-by-50 magic 0xA3D70A3E, so floor(50x/50) = x. Each block is
  executed on every 16-bit input before and after the change to prove it.

Output: config/europe/pal60_patches.json (consumed through config/europe/game_patches.json,
option "pal60") and a report of anything that does not fit, which must be reviewed by hand.

    python tools/make_pal60.py            # needs local/eu-staging/address_map.json
"""
from pathlib import Path
import bisect, collections, difflib, json, struct, sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import region_map as rm

PORT = rm.PORT
OUT = PORT / 'config/europe'
PATCHABLE = {0x09: 'addiu', 0x0A: 'slti', 0x0B: 'sltiu', 0x0C: 'andi', 0x0D: 'ori', 0x0E: 'xori', 0x0F: 'lui', 0x19: 'daddiu'}
MAGIC60 = 0x88888889
MAGIC50 = 0xA3D70A3E


def sext(x):
    return x - 0x10000 if x & 0x8000 else x


def run_block(words, regs, max_steps=64, keep=None):
    """Execute a straight-line integer block (the conversion arithmetic) on a register dict."""
    hi = lo = 0
    for w in words[:max_steps]:
        op, rs, rt, rd, sa, fn = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 0x3F
        g = lambda r: regs.get(r, 0) & 0xFFFFFFFF
        def s(r, v):
            if r:
                regs[r] = v & 0xFFFFFFFF
        if w == 0:
            continue
        if op == 0:
            if fn == 0x00: s(rd, g(rt) << sa)
            elif fn == 0x02: s(rd, g(rt) >> sa)
            elif fn == 0x03: s(rd, (g(rt) - (1 << 32) if g(rt) & 0x80000000 else g(rt)) >> sa)
            elif fn in (0x21, 0x2D): s(rd, g(rs) + g(rt))
            elif fn in (0x23, 0x2F): s(rd, g(rs) - g(rt))
            elif fn == 0x25: s(rd, g(rs) | g(rt))
            elif fn == 0x18:
                a = g(rs) - (1 << 32) if g(rs) & 0x80000000 else g(rs)
                b = g(rt) - (1 << 32) if g(rt) & 0x80000000 else g(rt)
                p = a * b
                lo, hi = p & 0xFFFFFFFF, (p >> 32) & 0xFFFFFFFF
                if rd:
                    s(rd, lo)  # EE MULT also writes rd
            elif fn == 0x10: s(rd, hi)
            elif fn == 0x12: s(rd, lo)
            elif fn == 0x2A:
                sa_, sb_ = g(rs), g(rt)
                sa_ = sa_ - (1 << 32) if sa_ & 0x80000000 else sa_
                sb_ = sb_ - (1 << 32) if sb_ & 0x80000000 else sb_
                s(rd, 1 if sa_ < sb_ else 0)
            elif fn == 0x2B: s(rd, 1 if g(rs) < g(rt) else 0)
            elif fn in (0x1A, 0x1B):  # DIV / DIVU
                a, b = g(rs), g(rt)
                if fn == 0x1A:
                    a = a - (1 << 32) if a & 0x80000000 else a
                    b = b - (1 << 32) if b & 0x80000000 else b
                if b:
                    q = abs(a) // abs(b) * (1 if (a < 0) == (b < 0) else -1)
                    lo, hi = q & 0xFFFFFFFF, (a - q * b) & 0xFFFFFFFF
            else:
                raise ValueError('unsupported %08x' % w)
        elif op == 0x0F: s(rt, (w & 0xFFFF) << 16)
        elif op == 0x0D: s(rt, g(rs) | (w & 0xFFFF))
        elif op == 0x09: s(rt, g(rs) + sext(w & 0xFFFF))
        elif op == 0x0C: s(rt, g(rs) & (w & 0xFFFF))
        elif op in (0x28, 0x29, 0x2B, 0x3F, 0x1F, 0x39):
            continue  # stores do not change registers
        elif op in (0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x37, 0x1E):
            if rt != keep:
                s(rt, 0x1234)  # loads: an arbitrary value, off the division's chain
        elif op in (1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17):
            continue  # straight-line proof: the division itself has no branch
        elif op == 0x31:
            continue  # LWC1 writes an FPU register
        else:
            raise ValueError('unsupported %08x' % w)
    return regs


class Pal60:
    # LUI upper halves of GS display values that differ between NTSC and PAL (odd-field
    # XYOFFSET Y 0x7900... in NTSC, 0x7800... in PAL), as (USA, Europe).
    # European constants that differ from the USA for another reason than 50/60 Hz or the
    # screen size (found by tools/bisect_pal60.py or by reading the code).
    NOT_TIMING = {
        0x1EE518: 'argument 50 where the USA passes 3 (FUN_001ee110): a different unit, kept as in Europe',
    }
    # Timing constants the 6/5 rule cannot prove, restored by hand after reading the code:
    # European address -> (European word, USA word, note).
    MANUAL = {
        0x291194: (0x3C024180, 0x3C0241A0, 'FUN_00291180: limit of a +1 per frame counter, 16 frames (50 Hz) -> 20 (60 Hz)'),
        0x2A22EC: (0x3C043FBB, 0x3C043FB1, 'FUN_002a22e0: limit 22/15 -> 25/18 of the counter that now steps 1/18 per frame'),
        0x2A22F4: (0x3484BBBC, 0x3484C71C, 'FUN_002a22e0: limit 22/15 -> 25/18 (low half)'),
        # Rewritten European code (found by comparing it instruction by instruction with the USA):
        0x1F0EB4: (0x3C033F99, 0x3C033F80, 'FUN_001f0a90: speed argument x1.2 at entry -> x1.0 (USA has none)'),
        0x1F0EBC: (0x3463999A, 0x34630000, 'FUN_001f0a90: x1.2 -> x1.0 (low half)'),
        0x252498: (0x3C03453B, 0x3C034561, 'FUN_00251a00: 3000.0 frames (1 min at 50 Hz) -> 3600.0'),
        0x2524A0: (0x34638000, 0x34630000, 'FUN_00251a00: 3000.0 -> 3600.0 (low half)'),
        0x29F208: (0x3C033F66, 0x3C033F40, 'FUN_0029e0e0: +0.9 per frame -> +0.75'),
        0x29F210: (0x34636666, 0x34630000, 'FUN_0029e0e0: 0.9 -> 0.75 (low half)'),
        0x27C004: (0x3C023F99, 0x3C023F80, 'FUN_0027ae00: vector scale 1.2 -> 1.0'),
        0x27C00C: (0x3444999A, 0x34440000, 'FUN_0027ae00: 1.2 -> 1.0 (low half)'),
        0x2B10E8: (0x24030BB8, 0x24030E10, 'FUN_002afff0: battle time limit, minutes x 3000 frames -> x 3600'),
        0x1A2674: (0x24020BB8, 0x24020E10, 'FUN_001a1f20: battle time limit set at start, minutes x 3000 frames -> x 3600 '
                                           '(the USA multiplies by 15 x 15 x 16 with shifts)'),
        0x28E0F0: (0x640500FA, 0x6405012C, 'orochi_block_28d0b8: 250 -> 300 frames stored at +0x78 (USA stores 300; '
                                           'the x50/60 conversion that follows is identity under pal60)'),
        0x1D627C: (0x3C030576, 0x3C03048D, 'orochi_block_1d5e10: elapsed frames / 3000 -> / 3600 (minutes; magic, sra 6)'),
        0x1D6280: (0x346319F1, 0x3463159F, 'orochi_block_1d5e10: / 3000 -> / 3600 (low half)'),
        0x22C56C: (0x3C046666, 0x3C045555, 'FUN_0022bfd0: animation step every 20 frames -> 24 (magic, sra 3)'),
        0x22C580: (0x34866667, 0x34865556, 'FUN_0022bfd0: / 20 -> / 24 (low half)'),
        0x22C988: (0x3C046666, 0x3C045555, 'FUN_0022c3e0: animation step every 20 frames -> 24 (magic, sra 3)'),
        0x22C990: (0x34866667, 0x34865556, 'FUN_0022c3e0: / 20 -> / 24 (low half)'),
        0x1CD300: (0x3C0251EB, 0x3C024444, 'orochi_referenced_001ccec8: value / 50 -> / 60 (magic, sra 4)'),
        0x1CD308: (0x3445851F, 0x34454445, 'orochi_referenced_001ccec8: / 50 -> / 60 (low half)'),
    }
    # Limits whose 60 Hz value does not fit the 16-bit field (the USA builds them with ORI + SLT):
    # only the generated C compares with the wide value. European address -> (word, 60 Hz value, note).
    MANUAL_WIDE = {
        0x2121B4: (0x28417530, 36000, 'FUN_00211f30: on-screen timer shown below 30000 frames (10 min at 50 Hz) '
                                      '-> 36000 (10 min at 60 Hz); the USA uses ORI 0x8CA0 + SLT'),
        # Floats the European code builds with a LUI alone (no ORI to carry the low half).
        0x27BBD4: (0x3C02C000, 0xBFD55555, 'FUN_0027ac10: velocity -2.0 -> -1.6667 (full float, LUI alone)'),
        0x27C034: (0x3C024000, 0x3FD55555, 'FUN_0027ae00: vector scale 2.0 -> 1.6667 (full float, LUI alone)'),
    }
    DISPLAY_LUIS = {(0x7900, 0x7800),
                    # Vertical display centre as a float: 2048 - 224/2 = 1936.0 (NTSC), 2048 - 256/2 = 1920.0 (PAL).
                    (0x44F2, 0x44F0)}

    def __init__(self):
        self.map = rm.AddressMap()
        self.us = rm.Image.from_elf(PORT / 'local/SLUS_216.62')
        self.eu = rm.Image.from_elf(rm.STAGING / 'eu/SLES_548.75')
        # Every module: the two disc overlays share their load address, so patches are keyed
        # by (module, address).
        self.images = {'main': (self.us, self.eu)}
        for module in ('ovl_00', 'ovl_01'):
            rec = self.map.data['modules'][module]
            self.images[module] = (
                rm.Image.from_overlay(rm.read_overlay(rm.US_ISO, int(rec['us_iso_offset'], 16), rec['us_bytes'])),
                rm.Image.from_overlay(rm.read_overlay(rm.EU_ISO, int(rec['eu_iso_offset'], 16), rec['eu_bytes'])))
        self.module = 'main'
        self.patches = {}      # (module, eu address) -> dict
        self.block_ranges = []
        self.review = []
        self.blocks = []

    def add(self, address, original, value, kind, note, module=None):
        module = module or self.module
        assert original >> 16 == value >> 16 and original != value
        old = self.patches.get((module, address))
        if old:
            assert old['value'] == '0x%08x' % value, 'conflicting patches at %s %#x' % (module, address)
            return
        self.patches[(module, address)] = dict(address='0x%08x' % address, original='0x%08x' % original,
                                               value='0x%08x' % value, kind=kind, note=note, module=module)

    def bodies(self, module='main'):
        """(name, us words, us start, eu words, eu start) of each changed function."""
        mod = self.map.modules[module]
        us_img, eu_img = self.images[module]
        funcs = sorted(mod.functions.items(), key=lambda kv: kv[1][0])
        starts = sorted(f[2] for _, f in funcs if f[2] is not None)
        for name, (s, e, t, changed) in funcs:
            if not changed or t is None:
                continue
            i = bisect.bisect_right(starts, t)
            end = starts[i] if i < len(starts) else t + (e - s)
            yield name, us_img.span(s, e), s, eu_img.span(t, end), t

    def us_low(self, words, k):
        """Low half the USA ORI gives the float built by the LUI words[k] (0 without ORI)."""
        if words is None:
            return 0
        ori, _ = self.lui_ori(words, k)
        return words[ori] & 0xFFFF if ori is not None else 0

    def patch_float(self, name, words, index, address, hi, lo, old, new):
        """Give the European float built at words[index] (LUI, and its ORI if any) the USA value."""
        w = words[index]
        ori, _ = self.lui_ori(words, index)
        exact = self.float_of(hi, lo)
        if ori is None and lo:
            note = ' (Europe has no ORI: %g instead of %g)' % (self.float_of(hi), exact)
        else:
            note = ''
        if (w & 0xFFFF) != hi:
            self.add(address, w, (w & 0xFFFF0000) | hi, 'float', '%s: float %g -> %g%s' % (name, old, exact, note))
        if ori is not None and (words[ori] & 0xFFFF) != lo:
            self.add(address + 4 * (ori - index), words[ori], (words[ori] & 0xFFFF0000) | lo, 'float',
                     '%s: float %g -> %g (low half)' % (name, old, exact))

    def goes_to_fpu(self, words, k):
        """The LUI at words[k] (possibly completed by an ORI) is moved to the FPU: a float constant."""
        rt = (words[k] >> 16) & 31
        regs = {rt}
        for j in range(k + 1, min(k + 8, len(words))):
            x = words[j]
            if x >> 26 == 0x0D and (x >> 21) & 31 in regs:
                regs.add((x >> 16) & 31)
            if x >> 26 == 0x11 and (x >> 21) & 31 == 4 and (x >> 16) & 31 in regs:
                return True
        return False

    @staticmethod
    def float_like(hi):
        """Upper half of a plausible float constant (|value| between ~1e-4 and ~1e9)."""
        exponent = (hi >> 7) & 0xFF
        return 0x70 <= exponent <= 0x9E

    def compare_pair(self, name, a, b, ua, ea, words=None, index=None, us_words=None, us_index=None):
        """One aligned instruction pair of a changed body (words/index: the European body,
        us_words/us_index: the USA body)."""
        if a == b:
            return
        op = a >> 26
        same_regs = (a & 0xFFFF0000) == (b & 0xFFFF0000)
        if op == 0x0F and same_regs:
            if abs(((b & 0xFFFF) - (a & 0xFFFF))) > 1:
                if us_words is not None and self.magic_division(name, us_words, us_index, words, index, ua, ea):
                    return
                hu, he = a & 0xFFFF, b & 0xFFFF
                fu, fe = self.float_of(hu), self.float_of(he)
                ratio = abs(fu / fe) if fe else 0
                floats = self.float_like(hu) and self.float_like(he) and (hu ^ he) & 0x8000 == 0
                if floats and ((words is not None and self.goes_to_fpu(words, index)) or abs(ratio - 1.2) < 0.02
                               or abs(ratio - 1 / 1.2) < 0.02):
                    self.patch_float(name, words, index, ea, hu, self.us_low(us_words, us_index), fe, fu)
                elif he == 0x3F99 and words is not None and self.used_as_factor(words, index + 1, (b >> 16) & 31) | \
                        self.used_as_factor(words, (self.lui_ori(words, index)[0] or index) + 1, self.lui_ori(words, index)[1]):
                    ori, _ = self.lui_ori(words, index)
                    self.add(ea, b, (b & 0xFFFF0000) | 0x3F80, 'factor', '%s: PAL speed factor 1.2 -> 1.0' % name)
                    if ori is not None:
                        self.add(ea + 4 * (ori - index), words[ori], words[ori] & 0xFFFF0000, 'factor', '%s: PAL speed factor 1.2 -> 1.0 (low half)' % name)
                elif (hu, he) in self.DISPLAY_LUIS:
                    self.add(ea, b, (b & 0xFFFF0000) | hu, 'lui', '%s: display constant %#06x -> %#06x' % (name, he, hu))
                else:
                    self.review.append(dict(function=name, usa='0x%08x' % ua, europe='0x%08x' % ea,
                                            usa_word='0x%08x' % a, europe_word='0x%08x' % b, reason='LUI changed, not a float'))
            return
        if op in PATCHABLE and same_regs and op != 0x0F:
            rs = (a >> 21) & 31
            ua_v, ea_v = (a & 0xFFFF, b & 0xFFFF) if op in (0x0C, 0x0D, 0x0E) else (sext(a & 0xFFFF), sext(b & 0xFFFF))
            if ea in self.NOT_TIMING:
                self.review.append(dict(function=name, europe='0x%08x' % ea, reason='excluded: ' + self.NOT_TIMING[ea]))
                return
            ue, uu = b & 0xFFFF, a & 0xFFFF
            gs_offset = (ue & 0xFF) == (uu & 0xFF) and {ue >> 8, uu >> 8} in ({0x78, 0x79}, {0x88, 0x87})
            if not gs_offset and abs(ua_v - ea_v) <= 0.05 * max(abs(ua_v), abs(ea_v), 1):
                # A few units apart on a large number: a resource or file index (the European
                # LINKDATA numbers its files differently), not a frame count or a screen size.
                self.review.append(dict(function=name, usa='0x%08x' % ua, europe='0x%08x' % ea,
                                        reason='identifier-like constant kept: %d (USA %d)' % (ea_v, ua_v)))
                return
            if rs == 0 or op in (0x0A, 0x0B, 0x0C, 0x0E):
                self.add(ea, b, (b & 0xFFFF0000) | (a & 0xFFFF), PATCHABLE[op],
                         '%s: %d -> %d' % (name, sext(b & 0xFFFF), sext(a & 0xFFFF)))
                return
            if rm.word_similar(a, b):
                return  # low half of a relocated address
            self.add(ea, b, (b & 0xFFFF0000) | (a & 0xFFFF), PATCHABLE[op],
                     '%s: %d -> %d (register base)' % (name, sext(b & 0xFFFF), sext(a & 0xFFFF)))
            return
        if rm.word_similar(a, b):
            return
        if op in (1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17) and same_regs:
            return  # branch offset moved with the inserted code
        self.review.append(dict(function=name, usa='0x%08x' % ua, europe='0x%08x' % ea,
                                usa_word='0x%08x' % a, europe_word='0x%08x' % b, reason='different instruction'))

    def conversion_block(self, name, words, start, index):
        """words[index] is a LUI 0x8888 inserted in Europe. Prove and patch the block."""
        lui = words[index]
        rt = (lui >> 16) & 31
        ori_at = next((k for k in range(index + 1, min(index + 4, len(words)))
                       if words[k] >> 26 == 0x0D and (words[k] >> 21) & 31 == rt and (words[k] >> 16) & 31 == rt), None)
        if ori_at is None or words[ori_at] & 0xFFFF != 0x8889:
            self.review.append(dict(function=name, europe='0x%08x' % (start + 4 * index), reason='magic LUI without ORI 0x8889'))
            return
        # Skeleton before the arithmetic: "bne zero,src,+3 / nop / beq zero,zero,skip / sh zero,..(delay)".
        # The count is in src; the arithmetic runs from after that skeleton to "andi res,res,0xffff".
        bne = next((k for k in range(index - 1, max(index - 8, -1), -1)
                    if words[k] >> 26 == 0x05 and (words[k] >> 16) & 31 == 0 and words[k] & 0xFFFF == 3), None)
        last = next((k for k in range(ori_at + 1, min(ori_at + 24, len(words)))
                     if words[k] >> 26 == 0x0C and words[k] & 0xFFFF == 0xFFFF), None)
        if bne is None or last is None or words[bne + 2] >> 26 != 0x04 or words[bne + 3] >> 26 != 0x29:
            self.review.append(dict(function=name, europe='0x%08x' % (start + 4 * index), reason='conversion block bounds'))
            return
        source = (words[bne] >> 21) & 31        # register holding the count (bne src,zero)
        result = (words[last] >> 21) & 31        # register ANDI'd at the end
        first = bne + 3
        branch_ops = (1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17)
        body = [w for w in words[first + 1:last] if w >> 26 not in branch_ops]
        patched = [((w & 0xFFFF0000) | (MAGIC50 >> 16)) if k == index else ((w & 0xFFFF0000) | (MAGIC50 & 0xFFFF)) if k == ori_at else w
                   for k, w in zip(range(first + 1, last), words[first + 1:last]) if w >> 26 not in branch_ops]
        ok_orig = ok_new = True
        for x in range(1, 0x10000):
            r1 = run_block(body, {source: x})[result] & 0xFFFF
            r2 = run_block(patched, {source: x})[result] & 0xFFFF
            ok_orig &= r1 == (50 * x // 60) & 0xFFFF
            ok_new &= r2 == x
            if not (ok_orig and ok_new):
                break
        if not (ok_orig and ok_new):
            self.review.append(dict(function=name, europe='0x%08x' % (start + 4 * index),
                                    reason='block is not floor(50x/60) or the 1/50 magic does not give x'))
            return
        a_lui, a_ori = start + 4 * index, start + 4 * ori_at
        # Every instruction of the block (skeleton, arithmetic, final mask, minimum-1 clamp and
        # its store) belongs to the conversion: no other rule may patch it.
        self.block_ranges.append((self.module, start + 4 * bne, start + 4 * min(last + 5, len(words))))
        self.add(a_lui, lui, (lui & 0xFFFF0000) | (MAGIC50 >> 16), 'conversion', '%s: 50 Hz conversion block, magic 1/60 -> 1/50' % name)
        self.add(a_ori, words[ori_at], (words[ori_at] & 0xFFFF0000) | (MAGIC50 & 0xFFFF), 'conversion',
                 '%s: 50 Hz conversion block, magic low half' % name)
        self.blocks.append(hex(a_lui))

    @staticmethod
    def float_of(hi, lo=0):
        return struct.unpack('<f', struct.pack('<I', ((hi & 0xFFFF) << 16) | (lo & 0xFFFF)))[0]

    def lui_ori(self, words, k):
        """(ori index or None, destination register) of the float built by the LUI at words[k]."""
        rt = (words[k] >> 16) & 31
        for j in range(k + 1, min(k + 4, len(words))):
            x = words[j]
            if x >> 26 == 0x0D and (x >> 21) & 31 == rt:
                return j, (x >> 16) & 31
        return None, rt

    def used_as_factor(self, words, start, reg):
        """The register goes to an FPU register (MTC1) whose first arithmetic use is MUL.S or DIV.S
        (as the divisor), so 1.0 removes the factor exactly."""
        for j in range(start, min(start + 12, len(words))):
            x = words[j]
            if x >> 26 == 0x11 and (x >> 21) & 31 == 4 and (x >> 16) & 31 == reg:
                f = (x >> 11) & 31
                for m in range(j + 1, min(j + 12, len(words))):
                    y = words[m]
                    if y >> 26 == 0x11 and (y >> 21) & 31 == 0x10:
                        ft, fs, fn = (y >> 16) & 31, (y >> 11) & 31, y & 0x3F
                        if f in (ft, fs):
                            return fn == 2 or (fn == 3 and ft == f)
                return False
        return False

    def pal_float(self, name, ea, eu0, j1, j2, ua, us0, i1, i2):
        """LUI float constants in inserted European code: the 1.2 speed factor, or a constant
        scaled by 5/6 next to its USA value. Returns the handled LUI indices."""
        handled = set()
        near_us = [(us0 + 4 * k, ua[k] & 0xFFFF) for k in range(max(0, i1 - 6), min(len(ua), i2 + 6))
                   if ua[k] >> 26 == 0x0F]
        for k in range(j1, j2):
            w = ea[k]
            if w >> 26 != 0x0F:
                continue
            hi = w & 0xFFFF
            ori, reg = self.lui_ori(ea, k)
            lo = ea[ori] & 0xFFFF if ori is not None else 0
            value = self.float_of(hi, lo)
            address = eu0 + 4 * k
            if hi == 0x3F99 and abs(value - 1.2) < 0.01:
                if not self.used_as_factor(ea, (ori if ori is not None else k) + 1, reg):
                    self.review.append(dict(function=name, europe='0x%08x' % address, reason='1.2 not used as a factor'))
                    continue
                self.add(address, w, (w & 0xFFFF0000) | 0x3F80, 'factor', '%s: PAL speed factor 1.2 -> 1.0' % name)
                if ori is not None:
                    self.add(eu0 + 4 * ori, ea[ori], ea[ori] & 0xFFFF0000, 'factor', '%s: PAL speed factor 1.2 -> 1.0 (low half)' % name)
                handled.add(k)
                continue
            for _, us_hi in near_us:
                us_value = self.float_of(us_hi)
                if value > 1 and us_value > 1 and abs(us_value / value - 1.2) < 0.02:
                    self.patch_float(name, ea, k, address, us_hi, 0, value, us_value)
                    handled.add(k)
                    break
        return handled

    @staticmethod
    def parse_division(words, k):
        """Division by a constant starting at the LUI words[k]: LUI/ORI magic, MULT with the dividend,
        MFHI, optional add-back of the dividend, SRA. Returns (magic, add_back, shift, dividend,
        first, last) with words[first:last] the arithmetic to execute, or None."""
        w = words[k]
        if w >> 26 != 0x0F:
            return None
        rt = (w >> 16) & 31
        ori = mreg = None
        for j in range(k + 1, min(k + 9, len(words))):
            x = words[j]
            if x >> 26 == 0x0D and (x >> 21) & 31 == rt:
                ori, mreg = j, (x >> 16) & 31
                break
        if ori is None:
            return None
        magic = ((w & 0xFFFF) << 16) | (words[ori] & 0xFFFF)
        mult = next((j for j in range(ori + 1, min(ori + 12, len(words)))
                     if words[j] >> 26 == 0 and words[j] & 0x3F == 0x18 and mreg in ((words[j] >> 21) & 31, (words[j] >> 16) & 31)), None)
        if mult is None:
            return None
        rs, rtm = (words[mult] >> 21) & 31, (words[mult] >> 16) & 31
        dividend = rtm if rs == mreg else rs
        mfhi = next((j for j in range(mult + 1, min(mult + 6, len(words))) if words[j] >> 26 == 0 and words[j] & 0x3F == 0x10), None)
        if mfhi is None:
            return None
        hreg = (words[mfhi] >> 11) & 31
        add_back = False
        j = mfhi + 1
        while j < min(mfhi + 4, len(words)):
            x = words[j]
            if x >> 26 == 0 and x & 0x3F in (0x21, 0x2D) and (x >> 11) & 31 == hreg and dividend in ((x >> 21) & 31, (x >> 16) & 31):
                add_back = True
            if x >> 26 == 0 and x & 0x3F == 0x03 and (x >> 16) & 31 == hreg:
                shift = (x >> 6) & 31
                return magic, add_back, shift, dividend, min(k, mult), min(j + 3, len(words))
            j += 1
        return None

    @staticmethod
    def divisor_of(magic, shift):
        return round(2 ** (32 + shift) / magic)

    def magic_division(self, name, ua, ui, ea, ei, us_addr, eu_addr):
        """Aligned LUIs of two divisions by different constants: rewrite the European magic so it
        divides by the USA divisor with the European shift and form, proven by execution."""
        du, de = self.parse_division(ua, ui), self.parse_division(ea, ei)
        if not du or not de:
            return False
        d_us, d_eu = self.divisor_of(du[0], du[2]), self.divisor_of(de[0], de[2])
        if d_us == d_eu:
            return False
        magic, add_back, shift, dividend, first, last = de
        new = -(-(1 << (32 + shift)) // d_us)
        if add_back != (new >= 1 << 31) or new >= 1 << 32:
            self.review.append(dict(function=name, europe='0x%08x' % eu_addr, reason='division %d -> %d needs another form' % (d_eu, d_us)))
            return True
        # Execute only the division: the magic (LUI, ORI) then MULT..SRA..sign fix, with the
        # dividend placed just before the MULT (the surrounding code computes it from memory).
        ori_abs = next(j for j in range(ei + 1, len(ea)) if ea[j] >> 26 == 0x0D and (ea[j] >> 21) & 31 == (ea[ei] >> 16) & 31)
        mult_abs = next(j for j in range(ori_abs + 1, len(ea)) if ea[j] >> 26 == 0 and ea[j] & 0x3F == 0x18)
        body = [ea[ei], ea[ori_abs]] + list(ea[mult_abs:last])
        lui_i, ori_i = 0, 1
        patched = list(body)
        patched[lui_i] = (body[lui_i] & 0xFFFF0000) | (new >> 16)
        patched[ori_i] = (body[ori_i] & 0xFFFF0000) | (new & 0xFFFF)
        import random
        rnd = random.Random(eu_addr)
        samples = list(range(0, 100000)) + [rnd.randrange(0, 1 << 26) for _ in range(20000)]
        try:
            probe = 7 * d_eu * d_us + 3
            r1, r2 = run_block(body, {dividend: probe}, keep=dividend), run_block(patched, {dividend: probe}, keep=dividend)
        except ValueError as error:
            self.review.append(dict(function=name, europe='0x%08x' % eu_addr, reason='division body not executable: %s' % error))
            return True
        cands = [r for r, v in r1.items() if v == probe // d_eu and r2.get(r) == probe // d_us]
        result = cands[0] if cands else None
        for n in samples if result is not None else []:
            r1, r2 = run_block(body, {dividend: n}, keep=dividend), run_block(patched, {dividend: n}, keep=dividend)
            if r1[result] != n // d_eu or r2[result] != n // d_us:
                self.review.append(dict(function=name, europe='0x%08x' % eu_addr, reason='division proof failed n=%d' % n))
                return True
        if result is None:
            self.review.append(dict(function=name, europe='0x%08x' % eu_addr, reason='division result register not found'))
            return True
        self.add(eu_addr, body[lui_i], patched[lui_i], 'divisor', '%s: x / %d -> x / %d (magic %#010x)' % (name, d_eu, d_us, new))
        self.add(eu_addr + 4 * (ori_abs - ei), body[ori_i], patched[ori_i], 'divisor', '%s: x / %d -> x / %d (low half)' % (name, d_eu, d_us))
        return True

    def matched_floats(self, module):
        """Functions counted as unchanged accept any LUI difference as a relocation, which also
        hides float constants scaled for 50 Hz (60.0 -> 50.0, 1/60 -> 1/50). Restore those whose
        USA/European ratio is the 6/5 frame-rate scale; list the other float changes for review."""
        us_img, eu_img = self.images[module]
        for name, (s, e, t, changed) in self.map.modules[module].functions.items():
            if changed or t is None:
                continue
            ua, ea = us_img.span(s, e), eu_img.span(t, t + (e - s))
            for k, (a, b) in enumerate(zip(ua, ea)):
                if a >> 26 != 0x0F or a == b or abs((a & 0xFFFF) - (b & 0xFFFF)) <= 1:
                    continue
                hu, he = a & 0xFFFF, b & 0xFFFF
                if not (self.float_like(hu) and self.float_like(he)) or (hu ^ he) & 0x8000:
                    continue
                if module == 'main' and t + 4 * k in self.MANUAL:
                    continue
                fu = self.float_of(hu, self.us_low(ua, k))
                ori, _ = self.lui_ori(ea, k)
                fe = self.float_of(he, ea[ori] & 0xFFFF if ori is not None else 0)
                ratio = fu / fe if fe else 0
                if abs(ratio - 1.2) < 0.03 or abs(ratio - 1 / 1.2) < 0.03:
                    self.patch_float(name, ea, k, t + 4 * k, hu, self.us_low(ua, k), fe, fu)
                else:
                    self.review.append(dict(module=module, function=name, europe='0x%08x' % (t + 4 * k),
                                            reason='float %g (USA %g) in an unchanged function, not a 6/5 scale' % (fe, fu)))

    def run(self):
        for address, (europe, usa, note) in self.MANUAL.items():
            assert self.eu.span(address, address + 4)[0] == europe, hex(address)
            self.add(address, europe, usa, 'manual', note, module='main')
        for module in ('main', 'ovl_00', 'ovl_01'):
            self.module = module
            self.matched_floats(module)
            self.run_module(module)
        self.module = 'main'
        # Last, so they replace the 16-bit approximation a LUI-only float may have received.
        for address, (europe, wide, note) in self.MANUAL_WIDE.items():
            assert self.eu.span(address, address + 4)[0] == europe, hex(address)
            self.patches[('main', address)] = dict(address='0x%08x' % address, original='0x%08x' % europe,
                                                   value='0x%08x' % europe, wide=wide, kind='manual-wide',
                                                   note=note, module='main')
        return self

    def run_module(self, module):
        for name, ua, us0, ea, eu0 in self.bodies(module):
            sm = difflib.SequenceMatcher(None, [rm.norm(w) for w in ua], [rm.norm(w) for w in ea], autojunk=False)
            for tag, i1, i2, j1, j2 in sm.get_opcodes():
                if tag == 'equal' or (tag == 'replace' and i2 - i1 == j2 - j1):
                    for k in range(i2 - i1):
                        self.compare_pair(name, ua[i1 + k], ea[j1 + k], us0 + 4 * (i1 + k), eu0 + 4 * (j1 + k), ea, j1 + k, ua, i1 + k)
                    continue
                # Inserted/replaced European code: conversion blocks, or code to review.
                inserted = range(j1, j2)
                magic = [k for k in inserted if ea[k] >> 26 == 0x0F and ea[k] & 0xFFFF == 0x8888]
                for k in magic:
                    self.conversion_block(name, ea, eu0, k)
                floats = self.pal_float(name, ea, eu0, j1, j2, ua, us0, i1, i2)
                if all(w == 0 for w in ea[j1:j2]) and i1 == i2:
                    continue  # alignment padding
                if not magic and not floats:
                    self.review.append(dict(module=module, function=name, usa='0x%08x' % (us0 + 4 * i1),
                                            europe='0x%08x' % (eu0 + 4 * j1), usa_words=i2 - i1, europe_words=j2 - j1,
                                            reason=tag))


def main():
    p = Pal60().run()
    inside = [key for key, x in p.patches.items() if x['kind'] != 'conversion'
              and any(m == key[0] and lo <= key[1] < hi for m, lo, hi in p.block_ranges)]
    for key in inside:
        x = p.patches.pop(key)
        p.review.append(dict(europe=x['address'], reason='dropped: inside a 50 Hz conversion block (' + x['note'] + ')'))
    print('dropped inside conversion blocks:', ['%s:%#x' % key for key in inside])
    kinds = collections.Counter(x['kind'] for x in p.patches.values())
    print('patches', len(p.patches), dict(kinds), 'conversion blocks', len(p.blocks))
    print('to review', len(p.review))
    for r in p.review[:80]:
        print('  ', r)
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / 'pal60_patches.json').write_text(json.dumps(dict(
        comment='Generated by tools/make_pal60.py: European instructions that get their USA (NTSC, 60 Hz) immediate '
                'back when the option pal60 is on. Every patch is an immediate of the same instruction.',
        patches=sorted(p.patches.values(), key=lambda x: (x['module'], int(x['address'], 16))),
        review=p.review), indent=1) + '\n')


if __name__ == '__main__':
    main()
