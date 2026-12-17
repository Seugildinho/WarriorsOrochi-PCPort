"""Find which pal60 patch causes a visual difference, by running the game with subsets of them.

Needs a diagnostic build: OROCHI_PATCH_MASK_BUILD=1 python tools/apply_game_patches.py, then the
usual build. Each test runs tools/run_probe.py with OROCHI_PAL60_RANGES selecting the patches that
stay on, presses START until the story select is up and measures a box of the screen (default: the
"STORY MODE" header, where the bug draws a golden box: mean R - B > threshold).

The video-mode patches (default 0x100000-0x124000: sceGsResetGraph mode, heights, offsets) stay on
in every test so the picture keeps the NTSC geometry the measurement expects, unless they alone
show the difference, in which case they are bisected too.

    python tools/bisect_pal60.py            # log in local/bisect/pal60-<time>.json
"""
from pathlib import Path
import argparse, datetime, json, os, subprocess, sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import png_stats
import region

PORT = region.PORT


def addresses():
    data = json.loads(region.config('pal60_patches.json').read_text())
    return sorted(int(p['address'], 16) for p in data['patches'])


def ranges_for(on):
    return ','.join('%x-%x' % (a, a + 4) for a in sorted(on)) or '0-0'


class Bisect:
    def __init__(self, args):
        self.args = args
        self.log = PORT / 'local/bisect' / ('pal60-%s.json' % datetime.datetime.now().strftime('%Y%m%d-%H%M%S'))
        self.log.parent.mkdir(parents=True, exist_ok=True)
        self.runs = []

    def measure(self, captures):
        best = None
        for frame in range(self.args.first_frame, self.args.last_frame + 1, 120):
            path = Path(captures) / ('frame-%d.png' % frame)
            if path.exists():
                r, g, b = png_stats.box_mean(str(path), *self.args.box)
                best = (r - b) if best is None else max(best, r - b)
        return best

    def bad(self, on, label):
        env = os.environ.copy()
        env['OROCHI_PAL60_RANGES'] = ranges_for(on)
        inputs = []
        for frame in (7200, 7800, 8400):
            inputs += ['--input', '%d:START' % frame, '--input', '%d:NONE' % (frame + 30)]
        subprocess.run([sys.executable, str(PORT / 'tools/run_probe.py'), '--seconds', str(self.args.seconds),
                        '--capture-frames', *inputs], cwd=PORT, env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)
        report = json.loads((PORT / 'relatorios/teste_boot.json').read_text())
        metric = self.measure(report['captures_directory'])
        verdict = metric is not None and metric > self.args.threshold
        entry = dict(label=label, patches=len(on), metric=metric, bad=verdict,
                     captures=report['captures_directory'], blocker=report.get('runtime_blocker'),
                     missing=report.get('first_missing_function'))
        self.runs.append(entry)
        self.log.write_text(json.dumps(self.runs, indent=1))
        print('%-28s patches=%3d metric=%s -> %s' % (label, len(on), metric, 'BAD' if verdict else 'ok'), flush=True)
        if metric is None:
            raise SystemExit('no capture in the measured frames: the run did not reach the story select')
        return verdict

    def search(self, base, candidates, label):
        """bad(base + candidates) holds and bad(base) does not: narrow candidates to one patch."""
        step = 0
        while len(candidates) > 1:
            step += 1
            half = len(candidates) // 2
            first, second = candidates[:half], candidates[half:]
            if self.bad(base | set(first), '%s %d: first %d' % (label, step, len(first))):
                candidates = first
            elif self.bad(base | set(second), '%s %d: second %d' % (label, step, len(second))):
                candidates = second
            else:
                # Needs patches from both halves: keep the first half on, look in the second.
                base = base | set(first)
                candidates = second
                print('  both halves needed: first half kept on', flush=True)
        return base, candidates[0]


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--seconds', type=int, default=175)
    p.add_argument('--box', type=int, nargs=4, default=[410, 22, 550, 42])
    p.add_argument('--threshold', type=float, default=20.0)
    p.add_argument('--first-frame', type=int, default=8520)
    p.add_argument('--last-frame', type=int, default=9240)
    p.add_argument('--video-lo', type=lambda s: int(s, 16), default=0x100000)
    p.add_argument('--video-hi', type=lambda s: int(s, 16), default=0x124000)
    args = p.parse_args()
    b = Bisect(args)
    every = addresses()
    video = {a for a in every if args.video_lo <= a < args.video_hi}
    rest = [a for a in every if a not in video]
    print('patches %d, video %d, rest %d; log %s' % (len(every), len(video), len(rest), b.log), flush=True)
    if not b.bad(set(every), 'all on'):
        raise SystemExit('the difference does not show with every patch on: nothing to find')
    if b.bad(video, 'video only'):
        base, culprit = b.search(set(), sorted(video), 'video')
    else:
        base, culprit = b.search(video, rest, 'rest')
    # Confirm: everything but the culprit must be clean.
    clean = not b.bad(set(every) - {culprit}, 'all but culprit')
    result = dict(culprit=hex(culprit), base_needed=len(base), all_but_culprit_clean=clean)
    b.runs.append(result)
    b.log.write_text(json.dumps(b.runs, indent=1))
    print('culprit %#x; everything else on is %s' % (culprit, 'clean' if clean else 'STILL BAD (more than one cause)'))


if __name__ == '__main__':
    main()
