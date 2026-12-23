"""Find stretched polygons in a GIF capture (logs/defeito-*.ogif) and say where they come from.

A triangle far longer than its neighbours of the same texture, and than the screen, is the
"texture stretched out of the picture" defect: the same rule as src/spike_detector.h, which also
measures it in the world (ground beside the camera is long on screen, not in the world) and
leaves out dust too faint to see.
For each one: the VBlank, the GIF packet that carried it (its size and register list tell the
VU1 program or the EE code apart), the texture, and the vertices around the bad one.

usage: python tools/find_spikes.py logs/defeito-<time>.ogif [--all]
"""
import argparse, collections, math, statistics, struct, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gif_capture

MINIMUM_TRIANGLES, MINIMUM_EDGE, TIMES_MEDIAN = 8, 700.0, 25.0
TIMES_WORLD, TIMES_WORLD_FLAT, FOCAL = 6.0, 25.0, 600.0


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


def depth(kick, vertex):
    return 1.0 if kick['fst'] else vertex[6]


def world_edge(kick):
    """The longest edge in the world: pixels times distance (1/Q)."""
    places = []
    for v in kick['verts']:
        distance = 1.0 / max(abs(depth(kick, v)), 1e-12)
        places.append(((v[0] - 256.0) * distance / FOCAL, (v[1] - 112.0) * 2.0 * distance / FOCAL, distance))
    return max(math.dist(a, b) for a, b in zip(places, places[1:] + places[:1]))


def visible(kick):
    """Touches the screen, and is not an additive (Cs*As + Cd) triangle whose light nobody would see."""
    xs, ys = [v[0] for v in kick['verts']], [v[1] for v in kick['verts']]
    if max(xs) <= 0 or min(xs) >= 512 or max(ys) <= 0 or min(ys) >= 448:
        return False
    light = max(2.0 * max(v[5][:3]) * v[5][3] / 128.0 for v in kick['verts'])
    return not (kick['abe'] and kick['alpha'] & 0xFF == 0x48) or light >= 32.0


def judge(group):
    """(index of the stretched triangle, how many are long, median edge), or None: SpikeDetector::finish."""
    edges = [edge(k) for k in group]
    long = [i for i, e in enumerate(edges) if e >= MINIMUM_EDGE and visible(group[i])]
    if len(group) < MINIMUM_TRIANGLES or not long or len(long) * 4 > len(group):
        return None
    worlds = [world_edge(k) for k in group]

    def badness(i):
        if any(not depth(group[i], v) > 0.0 for v in group[i]['verts']):
            return math.inf
        flat = len({v[2] for v in group[i]['verts']}) == 1
        return worlds[i] / (TIMES_WORLD_FLAT if flat else TIMES_WORLD)

    worst = max(long, key=badness)
    # The detector keeps the last 256 triangles for its medians.
    median = max(statistics.median_high(edges[-256:]), 1.0)
    if edges[worst] <= median * TIMES_MEDIAN or badness(worst) <= statistics.median_high(worlds[-256:]):
        return None
    return worst, len(long), median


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
            verdict = judge(group)
            if verdict is None:
                continue
            worst, long, median = verdict
            found += 1
            textures[texture] += 1
            if found > 20 and not args.all:
                continue
            kick = group[worst]
            at, loops, registers, order = kick['packet']
            print(f'VBlank {vblank}: texture {texture:#x} target {target:#x} {kind}, {len(group)} triangles, '
                  f'{long} long; median edge {median:.1f}, worst {edge(kick):.0f}')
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
