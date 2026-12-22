"""Find stretched polygons in a GIF capture (logs/defeito-*.ogif) and say where they come from.

A triangle far longer than its neighbours of the same texture, and than the screen, is the
"texture stretched out of the picture" defect: the same rule as src/spike_detector.h.
For each one: the VBlank, the GIF packet that carried it (its size and register list tell the
VU1 program or the EE code apart), the texture, and the vertices around the bad one.

usage: python tools/find_spikes.py logs/defeito-<time>.ogif [--all]
"""
import argparse, collections, statistics, struct, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gif_capture

MINIMUM_TRIANGLES, MINIMUM_EDGE, TIMES_MEDIAN = 8, 700.0, 25.0


class State(gif_capture.State):
    """gif_capture's GS state, remembering the packet and raw vertices of each kick."""

    def __init__(self):
        super().__init__()
        self.packet = (0, 0, 0, 0)

    def emit(self, verts):
        super().emit(verts)
        self.kicks[-1]['packet'] = self.packet


def walk(stream, state):
    """gif_capture.walk one GIFtag at a time, to know which packet a triangle came in."""
    at = 0
    while at + 16 <= len(stream):
        lo, hi = struct.unpack_from('<QQ', stream, at)
        loops, form, registers = lo & 0x7FFF, (lo >> 58) & 3, (lo >> 60) & 15 or 16
        size = 16 + (loops * registers * 16 if form == 0 else ((loops * registers + 1) // 2) * 16 if form == 1 else loops * 16)
        state.packet = (at, loops, registers, hi & ((1 << (4 * registers)) - 1))
        gif_capture.walk(stream[at:at + size], state)
        at += size


def edge(kick):
    points = [(v[0], v[1]) for v in kick['verts']]
    return max(max(abs(a[0] - b[0]), abs(a[1] - b[1])) for a, b in zip(points, points[1:] + points[:1]))


def groups(kicks):
    group, key = [], None
    for kick in kicks:
        if not kick['tme'] or not kick['kind'].startswith('tri'):
            continue
        new = (kick['tbp'], kick['fbp'], kick['kind'])
        if new != key and group:
            yield key, group
            group = []
        key = new
        group.append(kick)
    if group:
        yield key, group


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('capture', type=Path)
    parser.add_argument('--all', action='store_true', help='every spike, not only the first 20')
    args = parser.parse_args()
    state, found, triangles, textures = State(), 0, 0, collections.Counter()
    for vblank, (_, stream) in enumerate(gif_capture.frames(args.capture.read_bytes())):
        state.kicks, state.uploads = [], []
        walk(stream, state)
        for (texture, target, kind), group in groups(state.kicks):
            triangles += len(group)
            edges = [edge(k) for k in group]
            long = [i for i, e in enumerate(edges) if e >= MINIMUM_EDGE]
            median = max(statistics.median_high(edges), 1.0)
            if len(group) < MINIMUM_TRIANGLES or not long or len(long) * 4 > len(group) or max(edges) <= median * TIMES_MEDIAN:
                continue
            found += 1
            textures[texture] += 1
            if found > 20 and not args.all:
                continue
            worst = edges.index(max(edges))
            kick = group[worst]
            at, loops, registers, order = kick['packet']
            print(f'VBlank {vblank}: texture {texture:#x} target {target:#x} {kind}, {len(group)} triangles, '
                  f'{len(long)} long; median edge {median:.1f}, worst {max(edges):.0f}')
            print(f'  packet at {at:#x}: {loops} loops of {registers} registers {order:#x}; triangle {worst} of the group; '
                  f'alpha {kick["alpha"]:#x} blend {kick["abe"]} test {kick["test"]:#x} size {kick["tw"]}x{kick["th"]}')
            for i in range(max(0, worst - 2), min(len(group), worst + 3)):
                mark = '>' if i == worst else ' '
                print(f'  {mark} ' + '  '.join(f'({v[0]:.1f},{v[1]:.1f}) z={v[2]:#x} st=({v[4][0]:.3f},{v[4][1]:.3f})'
                                               for v in group[i]['verts']))
    print(f'{found} stretched group(s) in {triangles} textured triangles; textures: '
          + (', '.join(f'{t:#x} x{n}' for t, n in textures.most_common(8)) or 'none'))


if __name__ == '__main__':
    main()
