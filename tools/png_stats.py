"""Minimal PNG reader (8-bit RGB/RGBA, no interlace) for probe captures: no third-party module.

    python tools/png_stats.py <file.png> <x0> <y0> <x1> <y1>   # mean R, G, B of the box
"""
import struct, sys, zlib


def read_png(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'\x89PNG\r\n\x1a\n', 'not a PNG'
    pos, idat, width = 8, b'', None
    while pos < len(data):
        length, kind = struct.unpack_from('>I4s', data, pos)
        body = data[pos + 8:pos + 8 + length]
        if kind == b'IHDR':
            width, height, depth, color, _, _, interlace = struct.unpack('>IIBBBBB', body)
            assert depth == 8 and color in (2, 6) and interlace == 0, 'unsupported PNG format'
            channels = 3 if color == 2 else 4
        elif kind == b'IDAT':
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * channels
    rows, prev = [], bytearray(stride)
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - channels] if i >= channels else 0
            b = prev[i]
            c = prev[i - channels] if i >= channels else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return width, height, channels, rows


def box_mean(path, x0, y0, x1, y1):
    width, height, ch, rows = read_png(path)
    sums, n = [0, 0, 0], 0
    for y in range(y0, y1):
        r = rows[y]
        for x in range(x0, x1):
            for k in range(3):
                sums[k] += r[x * ch + k]
            n += 1
    return tuple(round(s / n, 1) for s in sums)


if __name__ == '__main__':
    print(box_mean(sys.argv[1], *map(int, sys.argv[2:6])))
