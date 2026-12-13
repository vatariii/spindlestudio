# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate the original Spindle Studio application icon (pure Python).

Draws a dark rounded tile with a pearlescent ring (peach -> gold -> lilac ->
lavender -> mauve by angle) around a spindle axis, supersampled for
anti-aliasing, and writes a multi-size PNG-in-ICO plus a 256 px PNG.

Usage: python scripts/make-icon.py <out.ico> [<out.png>]
"""
import math
import struct
import sys
import zlib

STOPS = [
    (0.00, (0xF3, 0xC6, 0x9A)),  # peach
    (0.22, (0xE9, 0xC2, 0x7A)),  # gold
    (0.45, (0xC3, 0xB1, 0xF2)),  # lilac
    (0.70, (0x9F, 0x94, 0xEE)),  # lavender
    (0.88, (0xC8, 0x9B, 0xBE)),  # mauve
    (1.00, (0xF3, 0xC6, 0x9A)),  # back to peach
]
TILE = (0x14, 0x15, 0x1D)
TILE_EDGE = (0x2A, 0x2B, 0x38)
AXIS = (0xEE, 0xEB, 0xF5)


def pearl(t):
    t %= 1.0
    for (a, ca), (b, cb) in zip(STOPS, STOPS[1:]):
        if a <= t <= b:
            f = (t - a) / (b - a)
            return tuple(ca[i] + (cb[i] - ca[i]) * f for i in range(3))
    return STOPS[0][1]


def rounded_rect_inside(x, y, s, r):
    # unit square [0, s) with corner radius r
    cx = min(max(x, r), s - r)
    cy = min(max(y, r), s - r)
    return (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def sample(x, y, s):
    """Return (r, g, b, a) in 0..1 for a point in a size-s canvas."""
    r_tile = s * 0.22
    if not rounded_rect_inside(x, y, s, r_tile):
        return (0, 0, 0, 0)
    inset = max(1.0, s / 64.0)
    edge = not rounded_rect_inside(x - inset, y - inset, s - 2 * inset, max(0.0, r_tile - inset)) if (
        inset <= x < s - inset and inset <= y < s - inset) else True
    col = TILE_EDGE if edge else TILE
    cx = cy = s / 2.0
    dx, dy = x - cx, y - cy
    d = math.hypot(dx, dy)
    ring_r = s * 0.30
    ring_w = s * 0.085
    if abs(d - ring_r) <= ring_w / 2:
        ang = (math.atan2(dy, dx) + math.pi * 0.75) / (2 * math.pi)
        col = pearl(ang)
    # spindle axis: a slim vertical capsule through the centre
    axis_w = s * 0.055
    axis_h = s * 0.50
    if abs(dx) <= axis_w / 2 and abs(dy) <= axis_h / 2:
        col = AXIS
    # hub
    if d <= s * 0.085:
        col = AXIS
    return (col[0] / 255.0, col[1] / 255.0, col[2] / 255.0, 1.0)


def render(size, ss=4):
    rows = []
    for py in range(size):
        row = bytearray()
        for px in range(size):
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in range(ss):
                for sx in range(ss):
                    x = (px + (sx + 0.5) / ss)
                    y = (py + (sy + 0.5) / ss)
                    r, g, b, a = sample(x, y, float(size))
                    acc[0] += r * a
                    acc[1] += g * a
                    acc[2] += b * a
                    acc[3] += a
            n = ss * ss
            a = acc[3] / n
            if a > 0:
                r, g, b = (acc[i] / acc[3] for i in range(3))
            else:
                r = g = b = 0.0
            row += bytes((round(r * 255), round(g * 255), round(b * 255), round(a * 255)))
        rows.append(bytes(row))
    return rows


def png_bytes(size, rows):
    raw = b"".join(b"\x00" + r for r in rows)

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    sizes = [16, 24, 32, 48, 64, 128, 256]
    images = []
    for s in sizes:
        images.append((s, png_bytes(s, render(s, 4 if s <= 64 else 3))))
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    entries = b""
    blobs = b""
    for s, data in images:
        dim = 0 if s >= 256 else s
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
        blobs += data
    with open(sys.argv[1], "wb") as f:
        f.write(header + entries + blobs)
    if len(sys.argv) > 2:
        with open(sys.argv[2], "wb") as f:
            f.write(images[-1][1])
    print("wrote", sys.argv[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
