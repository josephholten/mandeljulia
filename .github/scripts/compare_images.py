"""Compares renders with references of the same name, within a tolerance.

    python compare_images.py REFERENCE_DIR RENDER_DIR [NAME.png ...]

For CI's Windows smoke test: llvmpipe on Windows and on Linux may differ in a few pixels where
a fractal's boundary turns on the last bit, so single pixels may differ by any amount, but
the images as a whole must agree. Fails if a render is missing, has another size, or differs
too much: mean difference over 2.5%, or more than 5% of the pixels off by over a quarter of
the range. (A deep view rendered by a Radeon GPU and by llvmpipe differs by 1.8% and 3.3%; one
rendered with too few iterations, or without MPFR, by far more.) Standard library only
(8-bit, non-interlaced PNGs, as mjrender writes them).
"""

import struct
import sys
import zlib
from pathlib import Path

MAX_MEAN = 0.025
MAX_BAD_FRACTION = 0.05
BAD_DIFFERENCE = 64


def read_png(path):
    """Returns (width, height, channels, rows of bytes) of an 8-bit, non-interlaced PNG."""
    data = Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: not a PNG")
    pos, idat, header = 8, [], None
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat.append(body)
        elif kind == b"IEND":
            break
    width, height, depth, color, _, _, interlace = header
    channels = {0: 1, 2: 3, 4: 2, 6: 4}.get(color)
    if depth != 8 or channels is None or interlace:
        raise ValueError(f"{path}: unsupported PNG (depth {depth}, colour type {color})")
    raw = zlib.decompress(b"".join(idat))
    stride = width * channels
    rows, previous = [], bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind, line = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            a = line[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if kind == 1:
                line[x] = (line[x] + a) & 255
            elif kind == 2:
                line[x] = (line[x] + b) & 255
            elif kind == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        previous = line
    return width, height, channels, rows


def compare(reference, render):
    """Returns (mean difference 0..1, fraction of badly-off pixels), colour channels only."""
    w1, h1, c1, rows1 = read_png(reference)
    w2, h2, c2, rows2 = read_png(render)
    if (w1, h1) != (w2, h2):
        raise ValueError(f"size {w2}x{h2}, the reference is {w1}x{h1}")
    colour = min(c1, c2, 3)
    total, bad = 0, 0
    for row1, row2 in zip(rows1, rows2):
        for x in range(w1):
            worst = 0
            for k in range(colour):
                d = abs(row1[x * c1 + k] - row2[x * c2 + k])
                total += d
                worst = max(worst, d)
            bad += worst > BAD_DIFFERENCE
    return total / (w1 * h1 * colour * 255), bad / (w1 * h1)


def main():
    reference_dir, render_dir = Path(sys.argv[1]), Path(sys.argv[2])
    names = sys.argv[3:] or sorted(p.name for p in reference_dir.glob("*.png"))
    if not names:
        print(f"no references in {reference_dir}")
        return 1
    failed = 0
    for name in names:
        try:
            mean, bad = compare(reference_dir / name, render_dir / name)
        except (OSError, ValueError) as error:
            print(f"FAIL {name}: {error}")
            failed += 1
            continue
        ok = mean <= MAX_MEAN and bad <= MAX_BAD_FRACTION
        failed += not ok
        print(f"{'ok  ' if ok else 'FAIL'} {name}: mean difference {mean:.2%}, "
              f"{bad:.2%} of pixels off by more than {BAD_DIFFERENCE}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
