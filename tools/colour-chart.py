#!/usr/bin/env python3
"""Write the colour chart that the device's `pattern` command shows, as a PNG.

Same layout and values (raw sRGB) as cmdPattern in main/main.cpp, so a photo of
the Tab5 and a photo of this image on another display can be compared.
    python3 tools/colour-chart.py chart.png
"""
import re, struct, sys, zlib, pathlib

W, H = 1280, 720
src = (pathlib.Path(__file__).parent.parent / "components/hb_shell/src/palette.cpp").read_text()
m = re.search(r'\{"Backlit",\s*\{([^}]*)\}', src)
backlit = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{6})", m.group(1))]
assert len(backlit) >= 12
backlit = backlit[:12]  # as `pattern` shows them

prim = [0xFF0000, 0x00FF00, 0x0000FF, 0x00FFFF, 0xFF00FF, 0xFFFF00, 0xFFFFFF, 0x000000]
rows = [
    [i * 17 * 0x010101 for i in range(16)],
    prim,
    [(i * 255 // 7) << 16 for i in range(8)],
    [(i * 255 // 7) << 8 for i in range(8)],
    [(i * 255 // 7) for i in range(8)],
    backlit,
]
raw = bytearray()
for y in range(H):
    cols = rows[y // 120]
    n = len(cols)
    line = bytearray([0])
    for x in range(W):
        c = cols[min(n - 1, x * n // W)]
        # boundaries must match C: x0 = W*i//n
        i = 0
        while W * (i + 1) // n <= x:
            i += 1
        c = cols[i]
        line += bytes(((c >> 16) & 255, (c >> 8) & 255, c & 255))
    raw += line

def chunk(t, d):
    c = struct.pack(">I", len(d)) + t + d
    return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) \
    + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "colour-chart.png").write_bytes(png)
