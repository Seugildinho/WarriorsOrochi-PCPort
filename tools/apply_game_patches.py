"""Apply the region's game_patches.json to the generated code as runtime choices.

Each patch replaces the 16-bit immediate of one instruction (ADDIU, DADDIU, SLTI, SLTIU, ANDI, ORI,
XORI, LUI). In the generated C++ the literal becomes an expression of the options, e.g.
    (uint16_t)(0x7808 + (OrochiGamePatches::pal60 ? 256 : 0) + (OrochiGamePatches::fixedFieldOffset ? 65528 : 0))
so several options may change the same instruction (their immediate deltas add up). The options
are flags the port sets at startup (src/game_patches.cpp).

Instructions are found by the recompiler's header comment ("// 0x<address>: 0x<word> ..."), so
delay-slot copies (emitted once per branch path, without "ctx->pc = ...") are patched too. Every
rewritten line keeps its original statement in the comment; running again restores it first, so
the tool is idempotent and follows changes of the configuration. Lines rewritten by the former
format ("if (flag) { patched } else { original } // game patch: ...") are restored the same way.

A patch of an SLTI/SLTIU may instead give "wide": the C-level comparison constant, for a limit the
16-bit field cannot hold (e.g. 30000 frames at 50 Hz -> 36000 at 60 Hz). Only the generated C changes:
    < (int64_t)(int32_t)(OrochiGamePatches::pal60 ? 36000 : 30000)
For a LUI, "wide" is the whole 32-bit register value (a float the code builds without an ORI).
Such an instruction takes no other patch.

One change of operation is supported: SLLV -> DSLLV (same registers), for a bit number above 31 in
a 64-bit set of flags. It has no immediate, so the whole statement becomes
    if (OrochiGamePatches::wideHitMarks) { <64-bit shift> } else { <original> }

An option may list its patches inline ("patches") or in a file next to game_patches.json
("patches_file", e.g. the European pal60_patches.json). Run after generation (workflow does).
"""
from pathlib import Path
import json, re, struct, sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import region

PORT = region.PORT
import os
MASK_BUILD = os.environ.get('OROCHI_PATCH_MASK_BUILD', '') not in ('', '0')
MARK = '// game patch: '
SEPARATOR = ' | original: '
OLD_FORMAT = re.compile(r'^(\s*)if \(OrochiGamePatches::\w+\) \{ .* \} else \{ (.*) \} // game patch: .*$')
NEW_FORMAT = re.compile(r'^(\s*).*' + re.escape(MARK) + r'.*' + re.escape(SEPARATOR) + r'(.*)$')


def sext(x):
    return x - 0x10000 if x & 0x8000 else x


def literal_pattern(word):
    """(text of the immediate in the recompiler's statement, how to wrap a 16-bit expression)."""
    op, rs = word >> 26, (word >> 21) & 31
    imm = word & 0xFFFF
    if op == 0x09:
        return f'ADD32(GPR_U32(ctx, {rs}), {sext(imm) & 0xFFFFFFFF})', \
            lambda e: f'ADD32(GPR_U32(ctx, {rs}), (uint32_t)(int32_t)(int16_t){e})'
    if op == 0x19:
        return f'(int64_t)GPR_S64(ctx, {rs}) + (int64_t)(int32_t){sext(imm)})', \
            lambda e: f'(int64_t)GPR_S64(ctx, {rs}) + (int64_t)(int32_t)(int16_t){e})'
    if op == 0x0A:
        return f'< (int64_t)(int32_t){sext(imm)})', lambda e: f'< (int64_t)(int32_t)(int16_t){e})'
    if op == 0x0B:
        return f'< (uint64_t)(int64_t)(int32_t){sext(imm)})', lambda e: f'< (uint64_t)(int64_t)(int32_t)(int16_t){e})'
    if op in (0x0C, 0x0D, 0x0E):
        sym = {0x0C: '&', 0x0D: '|', 0x0E: '^'}[op]
        return f'{sym} (uint64_t)(uint16_t){imm})', lambda e: f'{sym} (uint64_t)(uint16_t){e})'
    if op == 0x0F:
        return f'(uint32_t){imm} << 16)', lambda e: f'(uint32_t){e} << 16)'
    raise AssertionError(f'unsupported patched instruction 0x{word:08x}')


def load_options():
    spec = json.loads(region.config('game_patches.json').read_text())
    by_address = {}
    for name, option in spec['options'].items():
        patches = list(option.get('patches', []))
        if option.get('patches_file'):
            patches += json.loads(region.config(option['patches_file']).read_text())['patches']
        for patch in patches:
            address, original, value = (int(patch[key], 0) for key in ('address', 'original', 'value'))
            shift = is_wider_shift(original, value)
            assert shift or original >> 16 == value >> 16, f'0x{address:x}: only the immediate may change'
            # ovl_01 shares its addresses with ovl_00 and lives in its own generated files.
            group = 'ovl_01' if patch.get('module') == 'ovl_01' else 'base'
            entry = by_address.setdefault((group, address), dict(original=original, options=[], wide=[], shift=[],
                                                                 module=patch.get('module', 'main')))
            assert entry['original'] == original, f'0x{address:x}: options disagree on the original word'
            if shift:
                entry['shift'].append(name)
            elif 'wide' in patch:
                assert original >> 26 in (0x0A, 0x0B, 0x0F) and value == original, \
                    f'0x{address:x}: wide patches are for SLTI/SLTIU/LUI'
                entry['wide'].append((name, int(patch['wide'])))
            else:
                entry['options'].append((name, ((value & 0xFFFF) - (original & 0xFFFF)) & 0xFFFF))
            assert not (entry['wide'] and entry['options']), f'0x{address:x}: a wide patch takes no other patch'
            assert not entry['shift'] or (len(entry['shift']) == 1 and not entry['wide'] and not entry['options']), \
                f'0x{address:x}: a changed shift takes no other patch'
    return by_address


def is_wider_shift(original, value):
    """SLLV rd, rt, rs -> DSLLV rd, rt, rs."""
    return original >> 26 == 0 and original & 0x7FF == 0x04 and value == original | 0x10


def restore(line):
    m = NEW_FORMAT.match(line) or OLD_FORMAT.match(line)
    return m.group(1) + m.group(2) if m else line


def ensure():
    by_address = load_options()
    elf = region.elf().read_bytes()
    generated = PORT / 'generated'
    pattern = re.compile(r'^\s*// 0x([0-9a-f]+): 0x([0-9a-f]{1,8}) ')
    files = {path: path.read_text(encoding='utf8') for path in sorted(generated.glob('*.cpp'))}
    wanted = {(g, f'{a:x}') for g, a in by_address}
    changed_files = 0
    rewritten = 0
    for path, text in files.items():
        newline = '\r\n' if '\r\n' in text else '\n'
        lines = text.split(newline)
        touched = False
        flags = set()
        group = 'ovl_01' if path.name.startswith('zzz_ovl01_') else 'base'
        # First undo every earlier patch in this file (configuration may have changed).
        for i, line in enumerate(lines):
            if MARK in line:
                original = restore(line)
                if original != line:
                    lines[i] = original
                    touched = True
        for i, line in enumerate(lines):
            m = pattern.match(line)
            if not m or (group, m.group(1)) not in wanted:
                continue
            address, word = int(m.group(1), 16), int(m.group(2), 16)
            entry = by_address[(group, address)]
            assert word == entry['original'], f'0x{address:x}: generated word 0x{word:08x} is not the configured original'
            # The statement follows, after an optional "ctx->pc = ...;" line.
            j = i + 1
            if lines[j].strip().startswith('ctx->pc = '):
                j += 1
            statement = lines[j]
            if entry['shift']:
                rs, rt, rd = (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31
                original = f'SET_GPR_S32(ctx, {rd}, (int32_t)SLL32(GPR_U32(ctx, {rt}), GPR_U32(ctx, {rs}) & 0x1F));'
                assert statement.strip() == original, f'0x{address:x}: unexpected shift "{statement.strip()}"'
                name = entry['shift'][0]
                indent = statement[:len(statement) - len(statement.lstrip())]
                lines[j] = (f'{indent}if (OrochiGamePatches::{name}) {{ SET_GPR_U64(ctx, {rd}, GPR_U64(ctx, {rt}) << '
                            f'(GPR_U32(ctx, {rs}) & 0x3F)); }} else {{ {original} }} {MARK}{name}{SEPARATOR}{original}')
                flags.add(name)
                entry['found'] = entry.get('found', 0) + 1
                touched = True
                rewritten += 1
                continue
            literal, wrap = literal_pattern(word)
            assert statement.count(literal) == 1, f'0x{address:x}: immediate not found in "{statement.strip()}"'
            # OROCHI_PATCH_MASK_BUILD=1 (diagnostic builds only): every pal60 patch also asks
            # OrochiGamePatches::enabledAt(address), so OROCHI_PAL60_RANGES can switch subsets on and
            # off at run time (tools/bisect_pal60.py). Normal builds read the flag alone.
            def condition(name):
                if MASK_BUILD and name == 'pal60':
                    return f'(OrochiGamePatches::pal60 && OrochiGamePatches::enabledAt(0x{address:x}u))'
                return f'OrochiGamePatches::{name}'
            if entry['wide'] and word >> 26 == 0x0F:
                expression = f'((uint32_t){word & 0xFFFF} << 16)'
                for name, wide in entry['wide']:
                    expression = f'({condition(name)} ? 0x{wide & 0xFFFFFFFF:08x}u : {expression})'
                replacement = f'(uint32_t){expression})'
                used = entry['wide']
            elif entry['wide']:
                expression = str(sext(word & 0xFFFF))
                for name, wide in entry['wide']:
                    expression = f'({condition(name)} ? {wide} : {expression})'
                replacement = literal.replace(f'(int32_t){sext(word & 0xFFFF)})', f'(int32_t){expression})')
                used = entry['wide']
            else:
                expression = '(uint16_t)(0x%x%s)' % (word & 0xFFFF, ''.join(
                    f' + ({condition(name)} ? {delta} : 0)' for name, delta in entry['options']))
                replacement = wrap(expression)
                used = entry['options']
            names = ', '.join(name for name, _ in used)
            lines[j] = statement.replace(literal, replacement) + ' ' + MARK + names + SEPARATOR + statement.strip()
            flags.update(name for name, _ in used)
            entry.setdefault('found', 0)
            entry['found'] += 1
            touched = True
            rewritten += 1
        if touched:
            new_text = newline.join(lines)
            if MASK_BUILD and 'pal60' in flags:
                flags.add('enabledAt')
            for name in sorted(flags):
                declaration = (f'namespace OrochiGamePatches {{ bool enabledAt(unsigned address); }}' if name == 'enabledAt'
                               else f'namespace OrochiGamePatches {{ extern bool {name}; }}')
                if declaration not in new_text:
                    anchor = '#include "ps2_stubs.h"'
                    assert new_text.count(anchor) == 1, f'{path.name}: include block not found'
                    new_text = new_text.replace(anchor, anchor + newline + declaration)
            if new_text != text:
                path.write_text(new_text, encoding='utf8', newline='')
                changed_files += 1
    missing = ['%s:%#x' % key for key, e in by_address.items() if not e.get('found')]
    # ELF check: every configured original is the word the region's executable has (main ELF).
    for (group, address), entry in by_address.items():
        if entry['module'] == 'main' and 0x100000 <= address < 0x100000 + len(elf) - 0x800:
            assert struct.unpack_from('<I', elf, address - 0x100000 + 0x800)[0] == entry['original'], \
                f'0x{address:x} differs in the ELF'
    assert not missing, f'patched instructions not found in generated code: {missing[:10]}'
    print(f'Game patches: {len(by_address)} instruction(s), {rewritten} generated line(s), {changed_files} file(s) updated',
          flush=True)


if __name__ == '__main__':
    ensure()
