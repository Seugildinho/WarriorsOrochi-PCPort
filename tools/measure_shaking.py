"""How much does the picture shake from one frame to the next?

usage: measure_shaking.py <folder of .pgm frames> [left,top,right,bottom in % of the picture]

The frames come from pcsx2_gs_replay with OROCHI_REPLAY_SEQUENCE. For each pair of
consecutive frames, finds the vertical and horizontal shift (in fractions of a pixel)
that best explains the change inside the region. A still panel must give 0; a field
drawn half a line off gives shifts that alternate up and down.
"""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools' / 'python_libs'))
import numpy as np


def load(path):
    data = path.read_bytes()
    _, size, _, rest = data.split(b'\n', 3)
    width, height = map(int, size.split())
    return np.frombuffer(rest, np.uint8, width * height).reshape(height, width).astype(np.float32)


def shift(a, b):
    """Least squares: b(x, y) = a(x - dx, y - dy) for small shifts."""
    middle = (a + b) / 2
    gy = (middle[2:, 1:-1] - middle[:-2, 1:-1]) / 2
    gx = (middle[1:-1, 2:] - middle[1:-1, :-2]) / 2
    d = (a - b)[1:-1, 1:-1]
    m = np.array([[(gy * gy).sum(), (gy * gx).sum()], [(gy * gx).sum(), (gx * gx).sum()]], np.float64)
    if np.linalg.det(m) < 1e-3:
        return 0.0, 0.0
    return tuple(np.linalg.solve(m, np.array([(gy * d).sum(), (gx * d).sum()], np.float64)))


def main():
    files = sorted(Path(sys.argv[1]).glob('*.pgm'))
    region = [float(v) for v in sys.argv[2].split(',')] if len(sys.argv) > 2 else [0, 0, 100, 100]
    previous, dy, dx, change = None, [], [], []
    for path in files:
        frame = load(path)
        h, w = frame.shape
        frame = frame[int(h * region[1] / 100):int(h * region[3] / 100), int(w * region[0] / 100):int(w * region[2] / 100)]
        if previous is not None:
            y, x = shift(previous, frame)
            dy.append(y)
            dx.append(x)
            change.append(float(np.abs(frame - previous).mean()))
        previous = frame
    dy, dx, change = np.array(dy), np.array(dx), np.array(change)
    turns = int(((dy[1:] * dy[:-1] < 0) & (np.minimum(np.abs(dy[1:]), np.abs(dy[:-1])) > 0.1)).sum())
    print(f'{len(files)} frames, {h} lines; change per frame: median {np.median(change):.3f}, largest {change.max():.2f}')
    print(f'vertical shift: median {np.median(np.abs(dy)):.3f} px, 95% {np.percentile(np.abs(dy), 95):.3f}, largest {np.abs(dy).max():.3f}')
    print(f'horizontal shift: median {np.median(np.abs(dx)):.3f} px, 95% {np.percentile(np.abs(dx), 95):.3f}, largest {np.abs(dx).max():.3f}')
    print(f'up-down turns (over 0.1 px both ways): {turns} of {max(len(dy) - 1, 0)}')
    if '-v' in sys.argv:
        print(' '.join(f'{v:+.2f}' for v in dy))


main()
