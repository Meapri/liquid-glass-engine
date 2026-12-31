#!/usr/bin/env python3
"""compare.py PLAIN GLASS OTHER LOG SCALE   three pictures of one window: without the bridge, with it, and with it
over another backdrop. Inside the cards of LOG the backdrop must show; everywhere else nothing may, to the pixel."""
import re, struct, sys, zlib


def png(path):
    data, at, body = open(path, "rb").read(), 8, b""
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        chunk = data[at + 8:at + 8 + size]
        at += size + 12
        if kind == b"IHDR":
            w, h, depth, color = struct.unpack(">IIBB", chunk[:10])
        body += chunk if kind == b"IDAT" else b""
    n, raw, rows, last = {2: 3, 6: 4}[color], zlib.decompress(body), [], bytearray()
    assert depth == 8
    last = bytearray(w * n)
    for y in range(h):
        f, line = raw[y * (w * n + 1)], bytearray(raw[y * (w * n + 1) + 1:(y + 1) * (w * n + 1)])
        for i in range(w * n if f else 0):
            a, b, c = line[i - n] if i >= n else 0, last[i], last[i - n] if i >= n else 0
            if f == 4:
                p = a + b - c
                b = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            line[i] = (line[i] + (a if f == 1 else b if f in (2, 4) else (a + b) // 2)) & 255
        rows.append(line)
        last = line
    return w, h, n, rows


plain, glass, other = map(png, sys.argv[1:4])
scale = float(sys.argv[5])
batch = open(sys.argv[4]).read().split(" activate ")[1].split(" surface ")[0]
cards = [[float(v) * scale for v in m] for m in re.findall(r"card \d+: ([\d.-]+),([\d.-]+) ([\d.-]+)x([\d.-]+)", batch)]
w, h, n, _ = glass
assert plain[:2] == glass[:2] == other[:2] and cards
inside = shows = outside = leaks = changed = 0
where = {}


def note(kind, x, y):
    b = where.setdefault(kind, [x, y, x, y])
    where[kind] = [min(b[0], x), min(b[1], y), max(b[2], x), max(b[3], y)]


for y in range(h):
    a, b, c = plain[3][y], glass[3][y], other[3][y]
    for x in range(w):
        i = x * n
        if any(cx <= x < cx + cw and cy <= y < cy + ch for cx, cy, cw, ch in cards):
            inside += 1
            shows += b[i:i + 3] != c[i:i + 3]
        elif not any(cx - 2 <= x < cx + cw + 2 and cy - 2 <= y < cy + ch + 4 for cx, cy, cw, ch in cards): # the rim and its shadow
            outside += 1
            if b[i:i + 3] != c[i:i + 3]:
                leaks += 1
                note("leaks", x, y)
            if a[i:i + 3] != b[i:i + 3]:
                changed += 1
                note("changed", x, y)
print(f"    {len(cards)} card(s), backdrop shows in {100 * shows / inside:.1f}% of them; outside {leaks} of {outside} pixels show it, {changed} differ from the plain window {where}")
sys.exit(not (shows > 0.8 * inside and (not leaks or where["leaks"][2] - where["leaks"][0] < 6) and changed < 0.01 * outside)) # a blinking text cursor is a few pixels wide
