"""USA (SLUS-21662) -> Europe (SLES-54875) address map, derived from the original discs.

The European executable and its two disc overlays are the same program rebuilt with small
changes: almost every function exists in both, at a shifted address. This tool proves each
correspondence, module by module (main ELF, ovl_00, ovl_01):

1. Code: each function of the USA maps (config/orochi.ranges.csv, overlay_0x.ranges.csv) is
   searched in the European image. Bodies must be identical apart from relocatable fields
   (J/JAL targets, LUI halves and low immediates based on a register other than $zero).
   A match is accepted when it is the only such body, when its neighbours on both sides
   share its shift, or when the callers' JAL targets point at it.
2. References: walking every matched pair in parallel, each JAL/J target, each LUI+low pair
   and each $gp-relative access yields a (USA address, European address) vote. Votes reach
   data and BSS as well as code, and functions whose body changed (their start address
   comes from their callers).
3. Segments: unanimous votes are merged into ranges with a constant delta; addresses with
   contradicting votes are listed and never translated.

Output (private, derived from the game): local/eu-staging/address_map.json
    python tools/region_map.py build
    python tools/region_map.py translate 0x1f2110 0x3387b0
    python tools/region_map.py translate --module ovl_00 0x83a810
"""
from pathlib import Path
import argparse, bisect, collections, csv, hashlib, json, struct

PORT = Path(__file__).resolve().parents[1]
STAGING = PORT / 'local/eu-staging'
MAP_FILE = STAGING / 'address_map.json'
US_ISO = PORT.parent / 'Warriors Orochi (USA).iso'
EU_ISO = PORT.parent / 'Warriors Orochi (Europe)' / 'Warriors Orochi (Europe).iso'
US_ELF_SHA = '40e68b87a4a000000a1b22b07f71f601073109c77fa3b8840d5286afe2eb75db'
EU_ELF_SHA = 'fa7df3743f0ad7de'  # prefix; the full value is recorded in the map

LOAD_BASE = 0x100000
LOAD_OFFSET = 0x800
OVERLAY_MAGIC = 0x336F574D  # "MWo3"
# USA overlay locations (config/overlay_0x.json); Europe found by header id.
OVERLAYS = {'ovl_00': (1, 0x37C000), 'ovl_01': (2, 0x39F800)}

IMM_OPS = {0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19,
           0x1A, 0x1B, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29,
           0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x31, 0x36, 0x37, 0x39, 0x3E, 0x3F}
# Loads/stores/ADDIU whose immediate can be the low half of a LUI-built address.
LO_OPS = {0x09, 0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x28, 0x29, 0x2B, 0x31, 0x37, 0x39, 0x3F, 0x1E, 0x1F}
GP = 28
K = 6


class Image:
    def __init__(self, words, base, end_mem):
        self.words = words
        self.base = base
        self.end_file = base + 4 * len(words)
        self.end_mem = end_mem

    @staticmethod
    def from_elf(path):
        raw = Path(path).read_bytes()
        phoff = struct.unpack_from('<I', raw, 0x1C)[0]
        kind, offset, vaddr, _, filesz, memsz = struct.unpack_from('<6I', raw, phoff)
        assert kind == 1 and vaddr == LOAD_BASE and offset == LOAD_OFFSET, 'unexpected first PT_LOAD'
        image = Image(struct.unpack_from('<%dI' % (filesz // 4), raw, LOAD_OFFSET), LOAD_BASE, LOAD_BASE + memsz)
        image.raw = raw
        return image

    @staticmethod
    def from_overlay(blob):
        header = struct.unpack_from('<8I', blob)
        assert header[0] == OVERLAY_MAGIC
        base, size, bss = header[2], header[3], header[5]
        size = max(size, len(blob) // 4 * 4)
        image = Image(struct.unpack_from('<%dI' % (size // 4), blob), base, base + size + bss)
        image.header = header
        image.raw = blob[:size]
        return image

    def word(self, va):
        return self.words[(va - self.base) >> 2]

    def span(self, start, end):
        return self.words[(start - self.base) >> 2:(end - self.base) >> 2]

    def contains(self, start, end):
        return self.base <= start and end <= self.end_file


def read_overlay(iso, offset, length=None):
    """Overlay bytes. The loader reads whole sectors: ovl_01 carries code after the size in its
    header (config/overlay_01.json 'bytes'), so callers may ask for more than the header size."""
    with open(iso, 'rb') as disc:
        disc.seek(offset)
        head = disc.read(32)
        size = struct.unpack_from('<I', head, 12)[0]
        disc.seek(offset)
        return disc.read(max(size, length or 0))


def find_overlay(iso, ident, start=0x300000, length=0x200000):
    with open(iso, 'rb') as disc:
        disc.seek(start)
        data = disc.read(length)
    for offset in range(0, len(data) - 32, 0x800):
        magic, number = struct.unpack_from('<II', data, offset)
        if magic == OVERLAY_MAGIC and number == ident:
            return start + offset
    raise RuntimeError('overlay %d not found' % ident)


def sext(x):
    return x - 0x10000 if x & 0x8000 else x


def norm(w):
    op = w >> 26
    if op in (2, 3):
        return w & 0xFC000000
    if op in IMM_OPS:
        return w & 0xFFFF0000
    return w


def word_similar(a, b):
    """Same instruction apart from a relocatable field."""
    if a == b:
        return True
    op = a >> 26
    if op != b >> 26:
        return False
    if op in (2, 3):
        return True
    if op == 0x0F:
        return (a & 0xFFFF0000) == (b & 0xFFFF0000)
    if op in LO_OPS or op == 0x0D:
        if (a & 0xFFFF0000) != (b & 0xFFFF0000):
            return False
        # A constant built from $zero is not an address: it must stay identical.
        return (a >> 21) & 31 != 0
    return False


def written_register(w):
    """Register an instruction writes (None when it writes none or only memory/FPU)."""
    op = w >> 26
    if op == 0:
        funct = w & 0x3F
        if funct in (8, 0x0C, 0x0D, 0x0F, 0x18, 0x19, 0x1A, 0x1B, 0x11, 0x13):
            return None  # jr, syscall, break, sync, mult/div, mthi/mtlo
        return (w >> 11) & 31
    if op == 3:
        return 31
    if op in (0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x18, 0x19, 0x1A, 0x1B,
              0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x37, 0x1E):
        return (w >> 16) & 31
    return None


def similar(xs, ys):
    """Bodies identical apart from relocatable fields. A low immediate may differ only when
    its base register holds a LUI-built address (or is $gp): struct offsets must match."""
    if len(xs) != len(ys):
        return False
    lui_based = set()
    for a, b in zip(xs, ys):
        if a != b:
            if not word_similar(a, b):
                return False
            op = a >> 26
            if op in LO_OPS or op == 0x0D:
                rs = (a >> 21) & 31
                if rs != GP and rs not in lui_based:
                    # Base set outside this range (Ghidra splits bodies into blocks): accept
                    # only a data-relocation sized shift; small changes are struct offsets.
                    delta = (sext(b & 0xFFFF) - sext(a & 0xFFFF)) if op != 0x0D else (b & 0xFFFF) - (a & 0xFFFF)
                    if abs(delta) < 0x100:
                        return False
        op = a >> 26
        rd = written_register(a)
        if op == 0x0F:
            lui_based.add((a >> 16) & 31)
        elif rd is not None:
            rs = (a >> 21) & 31
            rt = (a >> 16) & 31
            if op in (0x09, 0x0D, 0x19) and rs in lui_based:
                lui_based.add(rd)
            elif op == 0 and (a & 0x3F) in (0x20, 0x21, 0x25, 0x2C, 0x2D) and (rs in lui_based or rt in lui_based):
                lui_based.add(rd)  # address + index
            else:
                lui_based.discard(rd)
    return True


def function_key(name, start):
    """Range names repeat (RFU091, RFU116_SetSyscall, thunks): key functions by name@start."""
    return '%s@%x' % (name, start)


def read_rows(path, image):
    order = []
    for row in csv.DictReader(Path(path).open(encoding='utf8')):
        s, e = int(row['Start'], 16), int(row['End'], 16)
        if image.contains(s, e):
            order.append((function_key(row['Name'], s), s, e))
    order.sort(key=lambda x: x[1])
    return order


class Matcher:
    def __init__(self, us, eu, order):
        self.us, self.eu, self.order = us, eu, order
        self.eu_norm = tuple(norm(w) for w in eu.words)
        self.index = collections.defaultdict(list)
        for i in range(len(self.eu_norm) - K):
            self.index[self.eu_norm[i:i + K]].append(i)

    def fits(self, s, e, t):
        return self.eu.contains(t, t + (e - s)) and similar(self.us.span(s, e), self.eu.span(t, t + (e - s)))

    def match(self, hints):
        result = {}
        for name, s, e in self.order:
            hint = hints.get(s)
            if hint is not None and self.fits(s, e, hint):
                result[name] = hint
                continue
            body = self.us.span(s, e)
            if len(body) < K:
                continue
            nb = tuple(norm(w) for w in body)
            found = [self.eu.base + i * 4 for i in self.index.get(nb[:K], ())
                     if self.eu_norm[i:i + len(nb)] == nb and similar(body, self.eu.words[i:i + len(nb)])]
            if len(found) == 1:
                result[name] = found[0]
        added = 1
        while added:
            added = 0
            for pos, (name, s, e) in enumerate(self.order):
                if name in result:
                    continue
                shifts = []
                for step in (-1, 1):
                    j = pos + step
                    while 0 <= j < len(self.order) and self.order[j][0] not in result:
                        j += step
                    if 0 <= j < len(self.order):
                        shifts.append(result[self.order[j][0]] - self.order[j][1])
                if len(shifts) == 2 and shifts[0] == shifts[1] and self.fits(s, e, s + shifts[0]):
                    result[name] = s + shifts[0]; added += 1
        return result


def harvest(us, eu, order, matched, gp_us, gp_eu, votes, sources=None):
    """(USA, Europe) address pairs from relocated fields of matched functions.
    Corresponding instructions compute corresponding addresses, so a LUI pair is a vote
    even when the register was set on another path."""
    def vote(u, e, why):
        if LOAD_BASE <= u < 0x2000000:
            votes[u].add(e)
            if sources is not None:
                sources[(u, e)].append(why)
    for name, s, e in order:
        t = matched.get(name)
        if t is None:
            continue
        vote(s, t, name)
        hi_us, hi_eu = {}, {}
        for k in range((e - s) // 4):
            a, b = us.word(s + k * 4), eu.word(t + k * 4)
            op = a >> 26
            if op in (2, 3):
                vote((a & 0x3FFFFFF) << 2, (b & 0x3FFFFFF) << 2, name)
            elif op == 0x0F:
                rt = (a >> 16) & 31
                hi_us[rt] = (a & 0xFFFF) << 16
                hi_eu[rt] = (b & 0xFFFF) << 16
            elif op in LO_OPS or op == 0x0D:
                rs, rt = (a >> 21) & 31, (a >> 16) & 31
                la, lb = a & 0xFFFF, b & 0xFFFF
                if rs == GP and op != 0x0D and gp_us is not None:
                    vote((gp_us + sext(la)) & 0xFFFFFFFF, (gp_eu + sext(lb)) & 0xFFFFFFFF, name)
                elif rs in hi_us and (hi_us[rs] != hi_eu[rs] or la != lb):
                    # An identical LUI pair proves nothing (it is often a constant such as
                    # 0x32004e, not an address): only relocated pairs vote.
                    if op == 0x0D:
                        ua, ea = hi_us[rs] | la, hi_eu[rs] | lb
                    else:
                        ua, ea = (hi_us[rs] + sext(la)) & 0xFFFFFFFF, (hi_eu[rs] + sext(lb)) & 0xFFFFFFFF
                    # Same low half, only the LUI moved by whole 64 KiB: a partial base that
                    # crossed a 64 KiB boundary (e.g. 0x330000 vs 0x340000), not an object.
                    if not (la == lb and (ea - ua) % 0x10000 == 0):
                        vote(ua, ea, name)
                if op in (0x09, 0x0D, 0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x37) and rt != rs:
                    hi_us.pop(rt, None); hi_eu.pop(rt, None)


def gp_value(image):
    """$gp set by crt0: LUI/ADDIU into a register, then OR gp,rX,zero."""
    regs = {0: 0}
    for k in range(512):
        w = image.word(LOAD_BASE + 8 + k * 4)
        op, rs, rt = w >> 26, (w >> 21) & 31, (w >> 16) & 31
        if op == 0x0F:
            regs[rt] = (w & 0xFFFF) << 16
        elif op == 0x09 and rs in regs:
            regs[rt] = (regs[rs] + sext(w & 0xFFFF)) & 0xFFFFFFFF
        elif op == 0x0D and rs in regs:
            regs[rt] = regs[rs] | (w & 0xFFFF)
        elif op == 0 and (w & 0x3F) in (0x25, 0x2D) and (w >> 11) & 31 == GP and rt == 0 and rs in regs:
            return regs[rs]
    raise RuntimeError('entry code does not set $gp')


def solve(module, us, eu, order, gp_us, gp_eu, external_votes=None):
    """Iterate matching and harvesting until stable; resolve disputes by caller majority."""
    matcher = Matcher(us, eu, order)
    hints = {}
    for round_ in range(6):
        matched = matcher.match(hints)
        votes = collections.defaultdict(set)
        harvest(us, eu, order, matched, gp_us, gp_eu, votes)
        if external_votes:
            for u, v in external_votes.items():
                votes[u] |= v
        new_hints = {u: next(iter(v)) for u, v in votes.items() if len(v) == 1}
        if new_hints == hints:
            break
        hints = new_hints
    sources = collections.defaultdict(list)
    votes = collections.defaultdict(set)
    harvest(us, eu, order, matched, gp_us, gp_eu, votes, sources)
    fixed = dropped = 0
    for name, s, e in order:
        if name not in matched or len(votes.get(s, ())) < 2:
            continue
        ranked = sorted(votes[s], key=lambda t: len(sources[(s, t)]), reverse=True)
        best = ranked[0]
        if len(sources[(s, best)]) > len(sources[(s, ranked[1])]) and matcher.fits(s, e, best):
            if matched[name] != best:
                matched[name] = best; fixed += 1
        else:
            del matched[name]; dropped += 1
    votes = collections.defaultdict(set)
    harvest(us, eu, order, matched, gp_us, gp_eu, votes)
    missing = [(n, s, e) for n, s, e in order if n not in matched]
    print('%-7s functions %d matched %d changed %d (%d bytes); caller majority corrected %d dropped %d'
          % (module, len(order), len(matched), len(missing), sum(e - s for _, s, e in missing), fixed, dropped))
    return matched, votes


def align_changed(us, eu, order, matched, votes):
    """European starts of changed functions that no caller names: align each run of
    changed functions between two proven neighbours (difflib on masked words) and take
    a start only when it falls inside an aligned block of identical instructions."""
    import difflib
    known = {}
    for name, s, e in order:
        if name in matched:
            known[name] = matched[name]
        elif len(votes.get(s, ())) == 1:
            known[name] = next(iter(votes[s]))
    found = {}
    pos = 0
    while pos < len(order):
        if order[pos][0] in known:
            pos += 1
            continue
        first = pos
        while pos < len(order) and order[pos][0] not in known:
            pos += 1
        # Run order[first:pos] lacks starts. Bound it by the neighbours.
        if first == 0 or pos >= len(order):
            continue
        prev_name, ps, pe = order[first - 1]
        next_name, ns, ne = order[pos]
        if prev_name in matched:
            us_lo, eu_lo = pe, known[prev_name] + (pe - ps)
        else:
            us_lo, eu_lo = ps, known[prev_name]  # previous body changed: align it as well
        us_hi, eu_hi = ns, known[next_name]
        if not (us_lo < us_hi and eu_lo < eu_hi):
            continue
        ua, ea = us.span(us_lo, us_hi), eu.span(eu_lo, eu_hi)
        sm = difflib.SequenceMatcher(None, [norm(w) for w in ua], [norm(w) for w in ea], autojunk=False)
        blocks = sm.get_matching_blocks()
        for name, s, e in order[first:pos]:
            i = (s - us_lo) // 4
            for a, b, size in blocks:
                if a <= i < a + size and similar(ua[i:i + 1], ea[b + i - a:b + i - a + 1]):
                    found[name] = eu_lo + 4 * (b + i - a)
                    break
    return found


def segments(votes, lo, hi):
    pairs = sorted((u, next(iter(v))) for u, v in votes.items() if len(v) == 1 and lo <= u < hi)
    conflicts = sorted(u for u, v in votes.items() if len(v) > 1 and lo <= u < hi)
    segs = []
    for u, e in pairs:
        d = e - u
        if segs and segs[-1][2] == d:
            segs[-1][1] = u; segs[-1][3] += 1
        else:
            segs.append([u, u, d, 1])
    return segs, conflicts


def module_record(order, matched, votes, lo, hi, extra=None, aligned=None):
    segs, conflicts = segments(votes, lo, hi)
    functions = {}
    for name, s, e in order:
        t = matched.get(name)
        changed = t is None
        if t is None and len(votes.get(s, ())) == 1:
            t = next(iter(votes[s]))  # start proven by callers; the body changed
        if t is None and aligned and name in aligned:
            t = aligned[name]  # start proven by aligning the changed run between neighbours
        functions[name] = [hex(s), hex(e), hex(t) if t is not None else None, changed]
    record = dict(functions=functions,
                  segments=[dict(first=hex(a), last=hex(b), delta=d, votes=n) for a, b, d, n in segs],
                  conflicts=[hex(c) for c in conflicts])
    record.update(extra or {})
    return record


def build(args):
    us = Image.from_elf(args.us)
    eu = Image.from_elf(args.eu)
    assert hashlib.sha256(us.raw).hexdigest() == US_ELF_SHA, 'USA ELF is not the original SLUS_216.62'
    gp_us, gp_eu = gp_value(us), gp_value(eu)
    print('gp USA %#x Europe %#x' % (gp_us, gp_eu))
    main_order = read_rows(PORT / 'config/orochi.ranges.csv', us)
    main_matched, main_votes = solve('main', us, eu, main_order, gp_us, gp_eu)

    out = dict(us_elf_sha256=US_ELF_SHA, eu_elf_sha256=hashlib.sha256(eu.raw).hexdigest(),
               gp=[hex(gp_us), hex(gp_eu)], modules={})
    overlay_records = {}
    for module, (ident, us_offset) in OVERLAYS.items():
        spec = json.loads((PORT / ('config/overlay_%s.json' % module[-2:])).read_text())
        us_blob = read_overlay(US_ISO, us_offset, spec['bytes'])
        with open(US_ISO, 'rb') as disc:
            disc.seek(us_offset)
            assert hashlib.sha256(disc.read(spec['bytes'])).hexdigest() == spec['sha256'], module
        eu_offset = find_overlay(EU_ISO, ident)
        eu_blob = read_overlay(EU_ISO, eu_offset, spec['bytes'])
        uo, eo = Image.from_overlay(us_blob), Image.from_overlay(eu_blob)
        order = read_rows(PORT / ('config/overlay_%s.ranges.csv' % module[-2:]), uo)
        # Overlay code calls the main ELF: its main-ELF votes must agree with the main map.
        matched, votes = solve(module, uo, eo, order, gp_us, gp_eu)
        for u, v in votes.items():
            if not (uo.base <= u < uo.end_mem):
                main_votes[u] |= v
        overlay_records[module] = (order, matched, votes, uo, eo, dict(
            us_iso_offset=hex(us_offset), eu_iso_offset=hex(eu_offset),
            us_base=hex(uo.base), eu_base=hex(eo.base), us_bytes=len(uo.raw), eu_bytes=len(eo.raw),
            us_bss=uo.header[5], eu_bss=eo.header[5],
            us_header=[hex(x) for x in uo.header], eu_header=[hex(x) for x in eo.header],
            eu_sha256=hashlib.sha256(eo.raw).hexdigest()))
    aligned = align_changed(us, eu, main_order, main_matched, main_votes)
    out['modules']['main'] = module_record(main_order, main_matched, main_votes, LOAD_BASE, us.end_mem,
                                           dict(us_end_file=hex(us.end_file), eu_end_file=hex(eu.end_file),
                                                us_end_mem=hex(us.end_mem), eu_end_mem=hex(eu.end_mem)), aligned)
    for module, (order, matched, votes, uo, eo, extra) in overlay_records.items():
        out['modules'][module] = module_record(order, matched, votes, uo.base, uo.end_mem, extra,
                                               align_changed(uo, eo, order, matched, votes))
    for module, record in out['modules'].items():
        unknown = [n for n, f in record['functions'].items() if f[2] is None]
        print('%-7s segments %d conflicts %d; functions without European start: %d %s' % (
            module, len(record['segments']), len(record['conflicts']), len(unknown), unknown[:8]))
    STAGING.mkdir(parents=True, exist_ok=True)
    MAP_FILE.write_text(json.dumps(out, indent=1))
    print('wrote', MAP_FILE)


class ModuleMap:
    def __init__(self, record):
        self.record = record
        self.segs = [(int(s['first'], 16), int(s['last'], 16), s['delta']) for s in record['segments']]
        self.firsts = [s[0] for s in self.segs]
        self.functions = {}
        for name, (s, e, t, changed) in record['functions'].items():
            self.functions[name] = (int(s, 16), int(e, 16), int(t, 16) if t else None, changed)
        self.by_start = {v[0]: v for v in self.functions.values()}
        self.starts = sorted(self.by_start)
        self.conflicts = {int(c, 16) for c in record['conflicts']}

    def function_at(self, us):
        i = bisect.bisect_right(self.starts, us) - 1
        if i >= 0:
            f = self.by_start[self.starts[i]]
            if f[0] <= us < f[1]:
                return f
        return None

    def translate(self, us):
        if us in self.conflicts:
            raise KeyError('%#x has contradicting European addresses' % us)
        f = self.function_at(us)
        if f:
            s, e, t, changed = f
            if t is None:
                raise KeyError('%#x: function %#x has no proven European address' % (us, s))
            if changed and us != s:
                raise KeyError('%#x is inside function %#x, whose body changed in the European build' % (us, s))
            return t + (us - s)
        i = bisect.bisect_right(self.firsts, us) - 1
        if i >= 0:
            first, last, delta = self.segs[i]
            if us <= last:
                return us + delta
            if i + 1 < len(self.segs) and self.segs[i + 1][2] == delta:
                return us + delta  # between two proven points with the same shift
        raise KeyError('%#x has no proven European address' % us)


class AddressMap:
    """translate(us_addr, module='main') -> European address; raises KeyError when unproven.
    Overlay modules translate their own range and fall back to the main map."""

    def __init__(self, path=MAP_FILE):
        self.data = json.loads(Path(path).read_text())
        self.modules = {name: ModuleMap(rec) for name, rec in self.data['modules'].items()}

    def in_overlay(self, us):
        return 0x819000 <= us < 0x840000

    def translate(self, us, module='main'):
        if module != 'main' and self.in_overlay(us):
            return self.modules[module].translate(us)
        if self.in_overlay(us):
            raise KeyError('%#x is in the overlay range: give the module' % us)
        return self.modules['main'].translate(us)

    def function(self, us, module='main'):
        return self.modules[module].function_at(us)


def translate_cli(args):
    m = AddressMap()
    for a in args.addresses:
        us = int(a, 0)
        try:
            print('%#x -> %#x' % (us, m.translate(us, args.module)))
        except KeyError as error:
            print('%#x -> ? (%s)' % (us, error))


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('--us', default=str(PORT / 'local/SLUS_216.62'))
    b.add_argument('--eu', default=str(STAGING / 'eu/SLES_548.75'))
    t = sub.add_parser('translate')
    t.add_argument('--module', default='main')
    t.add_argument('addresses', nargs='+')
    a = p.parse_args()
    {'build': build, 'translate': translate_cli}[a.cmd](a)
