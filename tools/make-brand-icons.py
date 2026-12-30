#!/usr/bin/env python3
"""Draws the Amirant app icons for every platform from the one mark below. No dependencies.

    python3 tools/make-brand-icons.py            # writes the icons into custom/
    python3 tools/make-brand-icons.py --check    # fails when a committed icon differs from what this draws

The outline is that of custom/res/amirant-mark-white.svg; --check compares the two as well.
"""
import argparse
import math
import re
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MARK_SVG = ROOT / "custom/res/amirant-mark-white.svg"
MARK_SIZE = (290.0, 265.0)
MARK = (
    ((145, 0), (289.7, 265), (216.7, 196.7), (145, 67.6), (73.3, 196.7), (0.3, 265)),
    ((145, 153.2), (263.7, 264.7), (145, 198.2), (26.3, 264.7)),
)
PLATE = (0x0B, 0x0B, 0x0B)
INK = (0xFF, 0xFF, 0xFF)
SUBROWS = 8


def add_span(row, left, right, weight):
    """Adds the share of each pixel that lies between left and right."""
    left, right = max(left, 0.0), min(right, float(len(row)))
    if right <= left:
        return
    first, last = int(left), min(int(right), len(row) - 1)
    if first == last:
        row[first] += (right - left) * weight
        return
    row[first] += (first + 1 - left) * weight
    for x in range(first + 1, last):
        row[x] += weight
    row[last] += (right - last) * weight


def plate_span(y, start, side, radius):
    """Left and right edge of a rounded square at height y, or None."""
    if not start <= y <= start + side:
        return None
    into = min(y - start, start + side - y)
    inset = 0.0
    if into < radius:
        inset = radius - math.sqrt(max(radius ** 2 - (radius - into) ** 2, 0.0))
    return start + inset, start + side - inset


def draw(size, plate=1.0, radius=0.22, mark=0.64):
    """RGBA rows. plate: its side as a share of the picture; radius and mark: shares of the plate."""
    side = size * plate
    start = (size - side) / 2
    scale = side * mark / MARK_SIZE[0]
    # A triangle looks centred when it stands a little higher than its box
    left = (size - MARK_SIZE[0] * scale) / 2
    top = (size - MARK_SIZE[1] * scale) / 2 - side * 0.03
    shapes = [[(left + x * scale, top + y * scale) for x, y in shape] for shape in MARK]
    rows = []
    for py in range(size):
        back, front = [0.0] * size, [0.0] * size
        for sub in range(SUBROWS):
            y = py + (sub + 0.5) / SUBROWS
            span = plate_span(y, start, side, side * radius)
            if span:
                add_span(back, *span, 1 / SUBROWS)
            for shape in shapes:
                cuts = sorted(
                    x1 + (y - y1) * (x2 - x1) / (y2 - y1)
                    for (x1, y1), (x2, y2) in zip(shape, shape[1:] + shape[:1])
                    if (y1 <= y) != (y2 <= y)
                )
                for a, b in zip(cuts[::2], cuts[1::2]):
                    add_span(front, a, b, 1 / SUBROWS)
        row = bytearray()
        for b, f in zip(back, front):
            f = min(f, 1.0)
            row += bytes(round(p + (i - p) * f) for p, i in zip(PLATE, INK))
            row.append(round(255 * min(b, 1.0)))
        rows.append(bytes(row))
    return rows


def png(rows):
    size = len(rows)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + row for row in rows), 9)) + chunk(b"IEND", b""))


def small_mark(size):
    """The cut between the two parts must stay visible."""
    return 0.80 if size <= 32 else 0.72 if size <= 64 else 0.64


def ico(sizes):
    pictures = [png(draw(s, mark=small_mark(s))) for s in sizes]
    head = struct.pack("<HHH", 0, 1, len(sizes))
    offset = len(head) + 16 * len(sizes)
    for size, data in zip(sizes, pictures):
        head += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    return head + b"".join(pictures)


def argb(rows):
    """The two smallest pictures of an .icns: macOS reads a PNG there as noise. Four planes, in runs of literal bytes."""
    data = b"".join(rows)
    planes = (data[channel::4] for channel in (3, 0, 1, 2))
    return b"ARGB" + b"".join(bytes([len(part) - 1]) + part for plane in planes
                              for part in (plane[i:i + 128] for i in range(0, len(plane), 128)))


def icns():
    # macOS leaves a margin around the plate: 824 of 1024
    kinds = ((b"ic04", 16), (b"ic05", 32), (b"ic11", 32), (b"ic12", 64), (b"ic07", 128), (b"ic13", 256),
             (b"ic08", 256), (b"ic14", 512), (b"ic09", 512), (b"ic10", 1024))
    drawn = {s: draw(s, plate=824 / 1024, radius=0.225, mark=small_mark(s)) for s in sorted({s for _, s in kinds})}
    body = b""
    for kind, size in kinds:
        data = (argb if kind in (b"ic04", b"ic05") else png)(drawn[size])
        body += kind + struct.pack(">I", 8 + len(data)) + data
    return b"icns" + struct.pack(">I", 8 + len(body)) + body


def icons():
    yield "custom/res/icons/macx.icns", icns()
    yield "custom/deploy/windows/WindowsQGC.ico", ico((16, 24, 32, 48, 64, 128, 256))
    yield "custom/res/logo.png", png(draw(1024))
    for name, size in (("ldpi", 36), ("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        yield f"custom/deploy/android/res/drawable-{name}/icon.png", png(draw(size, mark=small_mark(size)))


def outline_of_svg():
    path = re.search(r'\bd="([^"]+)"', MARK_SVG.read_text(encoding="utf-8")).group(1)
    shapes = [re.findall(r"-?\d+(?:\.\d+)?", part) for part in path.split("Z") if part.strip()]
    return [[(float(x), float(y)) for x, y in zip(shape[::2], shape[1::2])] for shape in shapes]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="write nothing, fail on a difference")
    check = parser.parse_args().check
    if outline_of_svg() != [[(float(x), float(y)) for x, y in shape] for shape in MARK]:
        sys.exit(f"{MARK_SVG.relative_to(ROOT)}: another outline than in this script")
    stale = []
    for name, data in icons():
        file = ROOT / name
        if not check:
            file.write_bytes(data)
            print(f"{name}: {len(data)} bytes")
        elif not file.exists() or file.read_bytes() != data:
            stale.append(name)
    if stale:
        sys.exit("Not what tools/make-brand-icons.py draws: " + ", ".join(stale))


if __name__ == "__main__":
    main()
