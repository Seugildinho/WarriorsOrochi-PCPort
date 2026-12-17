"""Build config/europe/ from the USA configuration and the proven address map.

Every translated item is checked against the European disc bytes; nothing is copied
blindly. Items that cannot be proven (inside a function whose body changed, or whose
European bytes differ) are listed in config/europe/translation_report.json and left out
of the European files, never guessed.

Requires: local/eu-staging/address_map.json (python tools/region_map.py build).
    python tools/make_europe_profile.py
"""
from pathlib import Path
import bisect, csv, difflib, hashlib, json, re, struct, sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import region_map as rm

PORT = rm.PORT
USA = PORT / 'config'
OUT = PORT / 'config/europe'
EU_ELF_NAME = 'SLES_548.75'


class Profile:
    def __init__(self):
        self.map = rm.AddressMap()
        self.us = rm.Image.from_elf(PORT / 'local/SLUS_216.62')
        self.eu = rm.Image.from_elf(rm.STAGING / 'eu' / EU_ELF_NAME)
        assert hashlib.sha256(self.eu.raw).hexdigest() == self.map.data['eu_elf_sha256']
        self.images = {'main': (self.us, self.eu)}
        for module in ('ovl_00', 'ovl_01'):
            rec = self.map.data['modules'][module]
            self.images[module] = (rm.Image.from_overlay(rm.read_overlay(rm.US_ISO, int(rec['us_iso_offset'], 16), rec['us_bytes'])),
                                   rm.Image.from_overlay(rm.read_overlay(rm.EU_ISO, int(rec['eu_iso_offset'], 16), rec['eu_bytes'])))
        self.problems = []
        self.manual = []
        self._eu_starts = {}

    # ---- address translation -------------------------------------------------------
    def module_of(self, us, module='main'):
        return module if module != 'main' and self.map.in_overlay(us) else 'main'

    def eu_starts(self, module):
        if module not in self._eu_starts:
            mod = self.map.modules[module]
            self._eu_starts[module] = sorted(t for (s, e, t, c) in mod.functions.values() if t is not None)
        return self._eu_starts[module]

    def changed_body(self, module, s, e, t):
        """European words of a changed function: from its start to the next proven start."""
        us_img, eu_img = self.images[module]
        starts = self.eu_starts(module)
        i = bisect.bisect_right(starts, t)
        end = starts[i] if i < len(starts) else t + (e - s)
        return us_img.span(s, e), eu_img.span(t, end), end

    def interior(self, us, module, f):
        """Address inside a changed function: valid only inside an aligned identical block."""
        s, e, t, changed = f
        ua, ea, _ = self.changed_body(module, s, e, t)
        sm = difflib.SequenceMatcher(None, [rm.norm(w) for w in ua], [rm.norm(w) for w in ea], autojunk=False)
        i = (us - s) // 4
        for a, b, size in sm.get_matching_blocks():
            if a <= i < a + size and rm.word_similar(ua[i], ea[b + i - a]):
                return t + 4 * (b + i - a) + (us - s) % 4
        raise KeyError('%#x: inside changed function %#x, not in an aligned block' % (us, s))

    def tr(self, us, module='main'):
        module = self.module_of(us, module)
        try:
            return self.map.translate(us, module)
        except KeyError:
            f = self.map.function(us, module)
            if f and f[2] is not None and f[3]:
                return self.interior(us, module, f)
            raise

    def tr_hex(self, text, module='main', width=None):
        value = self.tr(int(text, 0), module)
        if width:
            return '0x%0*x' % (width, value)
        return hex(value)

    # ---- byte access ------------------------------------------------------------------
    def word(self, side, va, module='main'):
        us_img, eu_img = self.images[self.module_of(va, module)]
        return (us_img if side == 'us' else eu_img).word(va)

    def raw(self, side, start, end, module='main'):
        us_img, eu_img = self.images[self.module_of(start, module)]
        img = us_img if side == 'us' else eu_img
        return struct.pack('<%dI' % ((end - start) // 4), *img.span(start, end))

    def problem(self, kind, item, why):
        self.problems.append(dict(kind=kind, item=item, reason=str(why)))


def rename(name, us_start, eu_start):
    """FUN_00101c30 -> FUN_00101c40: names that carry their own USA address follow it."""
    m = re.match(r'^(.*?)(0*)([0-9a-f]+)$', name)
    if m and int(m.group(2) + m.group(3), 16) == us_start:
        width = len(m.group(2) + m.group(3))
        return '%s%0*x' % (m.group(1), width, eu_start)
    return name


def write_csv(path, rows):
    with path.open('w', newline='', encoding='utf8') as out:
        writer = csv.DictWriter(out, fieldnames=['Name', 'Start', 'End', 'Size'])
        writer.writeheader()
        writer.writerows(rows)


# Changed bodies whose boundaries the automatic alignment cannot prove, resolved by reading
# both disassemblies (tools/region_diff.py). None = the code does not exist in Europe.
MANUAL_RANGES = {
    'main': {
        'FUN_001e34a0@1e34a0': (0x1E38D0, 0x1E392C, 'Europe keeps only the prologue..JR ra 0x1e3924 (+delay); '
                                                    'next function at 0x1e3930'),
        'orochi_block_1e35d0@1e35d0': (None, None, 'tail of FUN_001e34a0 removed in Europe (52 words deleted)'),
        'orochi_block_1e35f0@1e35f0': (None, None, 'tail of FUN_001e34a0 removed in Europe'),
        'FUN_001e9260@1e9260': (0x1E9700, 0x1E9830, 'prologue 0x1e9700 .. JR ra 0x1e9828 (+delay); next at 0x1e9830'),
        'orochi_block_1e9480@1e9480': (None, None, 'tail of FUN_001e9260 rewritten in Europe'),
        'orochi_block_1e94a0@1e94a0': (None, None, 'tail of FUN_001e9260 rewritten in Europe'),
        'FUN_00123110@123110': (0x123120, 0x1232D8, 'prologue 0x123120 (frame 144, USA 128) .. JR ra 0x1232d0 (+delay); '
                                                   'next function at 0x1232e0'),
        'orochi_block_1905c0@1905c0': (0x1908C0, 0x190920, 'same LBU 22(s1) test, Europe first multiplies by the PAL '
                                                          'speed factor 1.2; next block at 0x190920'),
        'FUN_002457c0@2457c0':(0x246200, 0x24620C, 'same three words with the PAL constant 600 -> 500'),
        'FUN_00245800@245800': (0x246240, 0x246468, 'prologue 0x246240 .. JR ra 0x246460 (+delay); padding to 0x246470'),
        'orochi_block_2b8420@2b8420': (0x2B9410, 0x2B95E0, 'starts at the JAL proven by callers; Europe rewrote '
                                                         'the tail up to JR ra 0x2b95d8 (+delay)'),
        'orochi_block_2b84d0@2b84d0': (None, None, 'USA tail block absent from the rewritten European body'),
    },
}


# European code with no USA counterpart.
MANUAL_NEW_RANGES = {
    'main': [
        ('orochi_eu_helper_1e9190', 0x1E9190, 0x1E9348,
         'new in Europe: called by the shrunk FUN_001e34a0 (JAL 0x1e38f8) and FUN_001e9260 (JAL 0x1e9800), '
         'replacing their removed USA tail blocks; prologue .. JR ra 0x1e9340 (+delay)'),
    ],
}


# Game patches whose European instruction carries a PAL constant: same instruction at the
# same place in the aligned body, patch keeps the USA intent (the same immediate offset).
MANUAL_PATCHES = {
    ('fixedFieldOffset', 0x101C6C): (0x101C6C, 0x24027808, 0x24027800,
                                     'PAL odd-field XYOFFSET Y 0x7808 (USA 0x7908); patch removes the same +8 half line'),
}


def ranges(p, module, source, target):
    """Translate a range map. Unchanged bodies keep their size; a changed body runs to the
    next function's European start minus the USA gap that followed it."""
    mod = p.map.modules[module]
    rows = list(csv.DictReader(source.open(encoding='utf8')))
    rows.sort(key=lambda r: int(r['Start'], 16))
    out = []
    for k, row in enumerate(rows):
        s, e = int(row['Start'], 16), int(row['End'], 16)
        key = rm.function_key(row['Name'], s)
        manual = MANUAL_RANGES.get(module, {}).get(key)
        if manual:
            start, end, why = manual
            p.manual.append(dict(module=module, function=key, europe=[hex(start), hex(end)] if start else None, reason=why))
            if start is not None:
                out.append(dict(Name=rename(row['Name'], s, start), Start='0x%08X' % start, End='0x%08X' % end,
                                Size=str(end - start)))
            continue
        f = mod.functions.get(key)
        if f is None or f[0] != s:
            p.problem('range', row['Name'], 'not in the address map')
            continue
        _, _, t, changed = f
        if t is None:
            p.problem('range', row['Name'], 'no proven European start')
            continue
        if not changed:
            end = t + (e - s)
        else:
            end = None
            if k + 1 < len(rows):
                ns = int(rows[k + 1]['Start'], 16)
                nkey = rm.function_key(rows[k + 1]['Name'], ns)
                nf = mod.functions.get(nkey)
                nm = MANUAL_RANGES.get(module, {}).get(nkey)
                if nm and nm[0] is not None:
                    nf = (ns, None, nm[0], True)
                if nf and nf[2] is not None:
                    end = nf[2]
                    if ns > e:
                        # The USA body was followed by padding: drop the European padding too,
                        # keeping the delay slot of a final jump or branch.
                        img = p.images[module][1]
                        words = img.span(t, end)
                        last = len(words) - 1
                        while last >= 0 and words[last] == 0:
                            last -= 1
                        if last >= 0:
                            w = words[last]
                            op = w >> 26
                            is_jump = op in (2, 3, 1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17) or (op == 0 and (w & 0x3F) in (8, 9))
                            end = min(end, t + 4 * (last + (2 if is_jump else 1)))
            if end is None or end <= t:
                p.problem('range', row['Name'], 'end of changed body unknown')
                continue
        out.append(dict(Name=rename(row['Name'], s, t), Start='0x%08X' % t, End='0x%08X' % end, Size=str(end - t)))
    for name, start, end, why in MANUAL_NEW_RANGES.get(module, []):
        p.manual.append(dict(module=module, function=name, europe=[hex(start), hex(end)], reason=why))
        out.append(dict(Name=name, Start='0x%08X' % start, End='0x%08X' % end, Size=str(end - start)))
    out.sort(key=lambda r: int(r['Start'], 16))
    last = 0; prev = None
    for r in out:
        a, b = int(r['Start'], 16), int(r['End'], 16)
        if a < last:
            raise AssertionError('overlapping European ranges: %s and %s' % (prev, r))
        last = b; prev = r
    write_csv(target, out)
    return out


def coverage_gaps(p, module, us_rows_path, eu_rows):
    """European instruction spans covered by no range, beyond the USA gaps they replace."""
    us_rows = sorted((int(r['Start'], 16), int(r['End'], 16)) for r in csv.DictReader(us_rows_path.open(encoding='utf8')))
    eu = sorted((int(r['Start'], 16), int(r['End'], 16)) for r in eu_rows)
    def gaps(rows):
        result = []
        for (a, b), (c, d) in zip(rows, rows[1:]):
            if c > b:
                result.append((b, c))
        return result
    us_gap = sum(d - c for c, d in gaps(us_rows))
    eu_gaps = gaps(eu)
    eu_gap = sum(d - c for c, d in eu_gaps)
    big = sorted(eu_gaps, key=lambda g: g[0] - g[1])[:15]
    return dict(us_gap_bytes=us_gap, eu_gap_bytes=eu_gap, largest_eu_gaps=[[hex(a), hex(b), b - a] for a, b in big])


def analysis(p):
    src = json.loads((USA / 'analysis.json').read_text())
    out = dict(elf_sha256=p.map.data['eu_elf_sha256'],
               translated_from=dict(elf_sha256=src['elf_sha256'], tool='tools/make_europe_profile.py'))
    # Constructor table: same entries, translated.
    a, b = int(src['initializer_table_start'], 0), int(src['initializer_table_end'], 0)
    ea, eb = p.tr(a), p.tr(b - 4) + 4
    us_entries = p.us.span(a, b)
    eu_entries = p.eu.span(ea, eb)
    assert len(us_entries) == len(eu_entries) and all(p.tr(x) == y for x, y in zip(us_entries, eu_entries)), 'initializer table'
    out['initializer_table_start'] = '0x%08x' % ea
    out['initializer_table_end'] = '0x%08x' % eb
    out['evidence'] = src['evidence'] + ' [Europe: translated table, every entry checked against SLES_548.75.]'
    out['traced_entry_points'] = []
    for x in src['traced_entry_points']:
        try:
            out['traced_entry_points'].append(p.tr_hex(x))
        except KeyError as error:
            p.problem('traced_entry_point', x, error)
    out['recompile_sdk_functions'] = src['recompile_sdk_functions']
    # Indirect tables: every pointer field must hold the translated USA pointer.
    out['indirect_tables'] = []
    for table in src['indirect_tables']:
        start, end = int(table['start'], 0), int(table['end'], 0)
        stride = table.get('stride', 4)
        offsets = table.get('pointer_offsets', [0])
        try:
            es = p.tr(start)
            ee = es + (end - start)
            ok = True
            for rec in range(start, end, stride):
                for off in offsets:
                    if rec + off >= end:
                        continue
                    uw = p.us.word(rec + off)
                    ew = p.eu.word(es + (rec - start) + off)
                    if uw == 0 and table.get('allow_null'):
                        ok &= ew == 0
                    elif uw == 0:
                        ok &= ew == 0
                    else:
                        ok &= p.tr(uw) == ew
            if not ok:
                raise KeyError('table contents differ')
            t2 = dict(table, start='0x%08x' % es, end='0x%08x' % ee)
            t2['evidence'] = table['evidence'] + ' [Europe: translated; every pointer field checked.]'
            out['indirect_tables'].append(t2)
        except KeyError as error:
            p.problem('indirect_table', table['start'], error)
    # Jump tables: translated targets must be exactly the European table.
    out['jump_tables'] = []
    for table in src['jump_tables']:
        try:
            start, end = int(table['start'], 0), int(table['end'], 0)
            es = p.tr(start)
            targets = [p.tr(int(x, 0)) for x in table['expected_targets']]
            words = list(p.eu.span(es, es + (end - start)))
            if words != targets:
                raise KeyError('European table %s != translated %s' % ([hex(w) for w in words], [hex(t) for t in targets]))
            branch = p.tr(int(table['branch'], 0))
            if p.eu.word(branch) & 0xFC1FFFFF != 8:
                raise KeyError('no JR at translated branch %#x' % branch)
            out['jump_tables'].append(dict(table, start='0x%08x' % es, end='0x%08x' % (es + end - start),
                                           branch='0x%08x' % branch, expected_targets=[hex(t) for t in targets],
                                           evidence=table['evidence'] + ' [Europe: translated; table and JR checked.]'))
        except KeyError as error:
            p.problem('jump_table', table['start'], error)
    # Overlay direct calls: main-ELF function -> ovl_00 call sites (JAL words checked).
    out['overlay_direct_calls'] = {}
    for target, sites in src['overlay_direct_calls'].items():
        try:
            et = p.tr(int(target, 0))
            esites = []
            for site in sites:
                es = p.tr(int(site, 0), 'ovl_00')
                w = p.word('eu', es, 'ovl_00')
                if w >> 26 != 3 or (w & 0x3FFFFFF) << 2 != et:
                    raise KeyError('site %s: no JAL to %#x' % (site, et))
                esites.append(hex(es))
            out['overlay_direct_calls'][hex(et)] = esites
        except KeyError as error:
            p.problem('overlay_direct_call', target, error)
    out['verified_return_leaves'] = []
    for leaf in src['verified_return_leaves']:
        try:
            s = p.tr(int(leaf['start'], 0))
            if p.raw('eu', s, s + 8).hex() != leaf['bytes']:
                raise KeyError('bytes differ')
            out['verified_return_leaves'].append(dict(leaf, start='0x%08x' % s, caller='0x%08x' % p.tr(int(leaf['caller'], 0)),
                                                      evidence=leaf['evidence'] + ' [Europe: translated; bytes checked.]'))
        except KeyError as error:
            p.problem('return_leaf', leaf['start'], error)
    # Traced (supplemental) functions: body must be identical apart from relocations.
    for key, module in (('traced_functions', 'main'), ('overlay_traced_functions', 'ovl_00')):
        out[key] = []
        for fn in src[key]:
            try:
                s, e = int(fn['start'], 0), int(fn['end'], 0)
                es = p.tr(s, module)
                us_words = p.images[p.module_of(s, module)][0].span(s, e)
                eu_words = p.images[p.module_of(s, module)][1].span(es, es + (e - s))
                if not rm.similar(us_words, eu_words):
                    raise KeyError('body differs')
                body = struct.pack('<%dI' % len(eu_words), *eu_words)
                out[key].append(dict(fn, name=rename(fn['name'], s, es), start=hex(es), end=hex(es + e - s),
                                     sha256=hashlib.sha256(body).hexdigest(),
                                     evidence=fn['evidence'] + ' [Europe: translated; body identical apart from relocations.]'))
            except KeyError as error:
                p.problem(key, fn['name'], error)
    leftover = set(src) - set(out) - {'translated_from'}
    assert not leftover, 'analysis.json keys not handled: %s' % sorted(leftover)
    (OUT / 'analysis.json').write_text(json.dumps(out, indent=1) + '\n')
    return out


def fnv1a64(data):
    h = 0xCBF29CE484222325
    for byte in data:
        h = ((h ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def overlays(p):
    for index, module in ((0, 'ovl_00'), (1, 'ovl_01')):
        spec = json.loads((USA / ('overlay_%02d.json' % index)).read_text())
        rec = p.map.data['modules'][module]
        offset = int(rec['eu_iso_offset'], 16)
        with open(rm.EU_ISO, 'rb') as disc:
            disc.seek(offset)
            blob = disc.read(spec['bytes'])
        header = struct.unpack_from('<8I', blob)
        out = dict(spec, iso_offset=offset, base=rec['eu_base'], bss_bytes=header[5],
                   sha256=hashlib.sha256(blob).hexdigest(), fnv1a64='%016x' % fnv1a64(blob))
        out.pop('runtime_matches', None)  # to be confirmed by a European run
        for key in ('entry_reached', 'code_end'):
            if key in spec:
                try:
                    out[key] = p.tr_hex(spec[key], module)
                except KeyError:
                    # code_end is the end of the last function: translate its last word.
                    out[key] = hex(p.tr(int(spec[key], 0) - 4, module) + 4)
        if 'entries' in spec:
            out['entries'] = [p.tr_hex(x, module) for x in spec['entries']]
        (OUT / ('overlay_%02d.json' % index)).write_text(json.dumps(out, indent=2) + '\n')


def iso_directory(iso):
    """Files of the ISO9660 root and MODULES directories: name -> (offset, size)."""
    with open(iso, 'rb') as disc:
        disc.seek(16 * 2048)
        pvd = disc.read(2048)
        root = pvd[156:190]
        def read_dir(lba, size, prefix):
            disc.seek(lba * 2048)
            data = disc.read(size)
            result = {}
            pos = 0
            while pos < len(data):
                length = data[pos]
                if length == 0:
                    pos = (pos // 2048 + 1) * 2048
                    continue
                rec = data[pos:pos + length]
                lba_, size_ = struct.unpack_from('<I', rec, 2)[0], struct.unpack_from('<I', rec, 10)[0]
                flags, nlen = rec[25], rec[32]
                name = rec[33:33 + nlen].decode('ascii', 'replace').split(';')[0]
                if name not in ('\x00', '\x01'):
                    if flags & 2:
                        result.update(read_dir(lba_, size_, prefix + name + '/'))
                    else:
                        result[prefix + name] = (lba_ * 2048, size_)
                pos += length
            return result
        return read_dir(struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0], '')


def disc_layout(p):
    files = iso_directory(rm.EU_ISO)
    wanted = ['SYSTEM.CNF', EU_ELF_NAME, 'MODULES/IOPRP300.IMG', 'MODULES/MODULE_R.BIN']
    out = [dict(name=n, offset=files[n][0], size=files[n][1]) for n in wanted]
    with open(rm.EU_ISO, 'rb') as disc:
        disc.seek(files[EU_ELF_NAME][0])
        assert hashlib.sha256(disc.read(files[EU_ELF_NAME][1])).hexdigest() == p.map.data['eu_elf_sha256']
    (OUT / 'disc_layout.json').write_text('[\n' + ',\n'.join('  ' + json.dumps(x, separators=(',', ':')) for x in out) + '\n]\n')
    return files


def game_patches(p):
    spec = json.loads((USA / 'game_patches.json').read_text())
    out = dict(spec)
    out['options'] = {}
    for name, option in spec['options'].items():
        patches = []
        for patch in option['patches']:
            us = int(patch['address'], 0)
            original, value = int(patch['original'], 0), int(patch['value'], 0)
            manual = MANUAL_PATCHES.get((name, us))
            if manual:
                ea, eo, ev, why = manual
                assert p.eu.word(ea) == eo, '%s %#x: European word changed' % (name, ea)
                patches.append(dict(patch, address='0x%08x' % ea, original='0x%08x' % eo, value='0x%08x' % ev,
                                    note=patch['note'] + ' (Europe: ' + why + ')'))
                p.manual.append(dict(option=name, usa=patch['address'], europe=hex(ea), reason=why))
                continue
            try:
                ea = p.tr(us)
                ew = p.eu.word(ea)
                if ew == original:
                    patches.append(dict(patch, address='0x%08x' % ea))
                elif ew >> 16 == original >> 16:
                    # Same instruction, different European constant (PAL): keep the patch's
                    # intent only when the change is the same offset as in the USA.
                    delta = (value & 0xFFFF) - (original & 0xFFFF)
                    nv = (ew & 0xFFFF0000) | (((ew & 0xFFFF) + delta) & 0xFFFF)
                    p.problem('game_patch', '%s %s' % (name, patch['address']),
                              'European original %#010x differs from USA %#010x (PAL constant); proposed value %#010x not applied'
                              % (ew, original, nv))
                else:
                    raise KeyError('instruction differs: %#010x' % ew)
            except KeyError as error:
                p.problem('game_patch', '%s %s' % (name, patch['address']), error)
        out['options'][name] = dict(option, patches=patches)
    out['comment'] = spec['comment'] + ' Europe: addresses translated by tools/make_europe_profile.py; each original word checked in SLES_548.75.'
    # 60 Hz: the European PAL adaptations undone (tools/make_pal60.py writes the list).
    out['options']['pal60'] = dict(
        variable='OROCHI_50HZ',
        source='tools/make_pal60.py: aligned USA/Europe instructions whose immediate differs, the 1.2 PAL speed factor, '
               'the 50 Hz conversion blocks and frame divisions, each proven against SLES_548.75',
        patches_file='pal60_patches.json')
    (OUT / 'game_patches.json').write_text(json.dumps(out, indent=2) + '\n')


def elf_load_end(image_raw, vaddr):
    """vaddr + memsz of the PT_LOAD starting at vaddr."""
    phoff = struct.unpack_from('<I', image_raw, 28)[0]
    phnum = struct.unpack_from('<H', image_raw, 44)[0]
    for i in range(phnum):
        kind, _, va, _, _, memsz = struct.unpack_from('<6I', image_raw, phoff + 32 * i)
        if kind == 1 and va == vaddr:
            return va + memsz
    raise KeyError('no PT_LOAD at %#x' % vaddr)


def addresses(p, eu_analysis):
    """config/addresses.json (USA, named) -> config/europe/addresses.json (resolved, checked)."""
    spec = json.loads((USA / 'addresses.json').read_text())
    gp_us, gp_eu = (int(x, 16) for x in p.map.data['gp'])
    traced = {}
    for key in ('traced_functions', 'overlay_traced_functions'):
        for fn in eu_analysis[key]:
            traced[int(fn['start'], 0)] = '%s_0x%x' % (fn['name'], int(fn['start'], 0))
    out = {}
    for name, item in spec['addresses'].items():
        kind = item['kind']
        if kind == 'code_list':
            values = []
            for x in item['usa']:
                try:
                    eu = p.tr(int(x, 0))
                    if not rm.word_similar(p.us.word(int(x, 0)), p.eu.word(eu)):
                        raise KeyError('instruction differs at %#x' % eu)
                    values.append(hex(eu))
                except KeyError as error:
                    p.problem('address', '%s %s' % (name, x), error)
            out[name] = dict(kind=kind, value=values, usa=item['usa'])
            continue
        us = int(item['usa'], 0)
        try:
            if kind in ('code', 'ovl_00', 'ovl_01'):
                module = 'main' if kind == 'code' else kind
                eu = p.tr(us, module)
                if not rm.word_similar(p.word('us', us, module), p.word('eu', eu, module)):
                    raise KeyError('instruction differs at %#x' % eu)
                value = hex(eu)
            elif kind == 'data':
                value = hex(p.tr(us))
            elif kind == 'gp':
                assert us == gp_us, 'USA $gp'
                value = hex(gp_eu)
            elif kind == 'gp_offset':
                eu = p.tr((gp_us + us) & 0xFFFFFFFF)
                off = eu - gp_eu
                value = ('-' if off < 0 else '') + hex(abs(off))
            elif kind == 'traced':
                eu = p.tr(us)
                if eu not in traced:
                    raise KeyError('no traced function at %#x' % eu)
                out[name] = dict(kind=kind, value=traced[eu], address=hex(eu), usa=item['usa'])
                continue
            elif kind == 'overlay_base':
                assert us == int(p.map.data['modules']['ovl_00']['us_base'], 16)
                value = p.map.data['modules']['ovl_00']['eu_base']
            elif kind == 'overlay_end':
                us_base = int(p.map.data['modules']['ovl_00']['us_base'], 16)
                eu_base = int(p.map.data['modules']['ovl_00']['eu_base'], 16)
                assert us == elf_load_end(p.us.raw, us_base), 'USA overlay PT_LOAD end'
                value = hex(elf_load_end(p.eu.raw, eu_base))
            elif kind == 'code_end':
                value = hex(p.tr(us - 4) + 4)
            else:
                raise KeyError('unknown kind ' + kind)
            out[name] = dict(kind=kind, value=value, usa=item['usa'])
        except (KeyError, AssertionError) as error:
            p.problem('address', name, error)
    doc = dict(comment='Generated by tools/make_europe_profile.py from config/addresses.json; every value checked '
                       'against SLES_548.75 and its overlays.', addresses=out)
    (OUT / 'addresses.json').write_text(json.dumps(doc, indent=1) + '\n')


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    p = Profile()
    report = {}
    main_rows = ranges(p, 'main', USA / 'orochi.ranges.csv', OUT / 'orochi.ranges.csv')
    report['main_ranges'] = len(main_rows)
    report['main_coverage'] = coverage_gaps(p, 'main', USA / 'orochi.ranges.csv', main_rows)
    for index, module in ((0, 'ovl_00'), (1, 'ovl_01')):
        rows = ranges(p, module, USA / ('overlay_%02d.ranges.csv' % index), OUT / ('overlay_%02d.ranges.csv' % index))
        report[module + '_ranges'] = len(rows)
    eu_analysis = analysis(p)
    addresses(p, eu_analysis)
    overlays(p)
    disc_layout(p)
    game_patches(p)
    report['manual_ranges'] = p.manual
    report['problems'] = p.problems
    (OUT / 'translation_report.json').write_text(json.dumps(report, indent=1) + '\n')
    print(json.dumps({k: v for k, v in report.items() if k != 'problems'}, indent=1))
    print('problems:', len(p.problems))
    for x in p.problems:
        print('  ', x['kind'], x['item'], '-', x['reason'][:150])


if __name__ == '__main__':
    main()
