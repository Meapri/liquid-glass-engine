"""contrast.py DIR   WCAG contrast of both inks against every glass pixel in the label-free shots."""
import struct, sys, zlib

def png(path):
    data = open(path, "rb").read(); at = 8; body = b""
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8]); chunk = data[at + 8:at + 8 + n]; at += 12 + n
        if kind == b"IHDR": w, h, depth, color = struct.unpack(">IIBB", chunk[:10])
        if kind == b"IDAT": body += chunk
    assert depth == 8; bpp = {2: 3, 6: 4}[color]; raw = zlib.decompress(body); stride = w * bpp; rows = []; last = bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]; row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        if f == 1:
            for i in range(bpp, stride): row[i] = (row[i] + row[i - bpp]) & 255
        elif f == 2:
            for i in range(stride): row[i] = (row[i] + last[i]) & 255
        elif f == 3:
            for i in range(stride): row[i] = (row[i] + ((row[i - bpp] if i >= bpp else 0) + last[i]) // 2) & 255
        elif f == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0; b = last[i]; c = last[i - bpp] if i >= bpp else 0
                p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[i] = (row[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(row); last = row
    return w, h, bpp, rows

lin = [(v / 255 / 12.92) if v / 255 <= .04045 else ((v / 255 + .055) / 1.055) ** 2.4 for v in range(256)]
Y = lambda r, g, b: .2126 * lin[r] + .7152 * lin[g] + .0722 * lin[b]
hexY = lambda s: Y(*bytes.fromhex(s[1:]))
ratio = lambda a, b: (max(a, b) + .05) / (min(a, b) + .05)
inks = {"light": ("#141317", "#3f3c44"), "dark": ("#fdf7fe", "#d5cfd9")}
bad = 0
theme = sys.argv[2]
for pattern in ("stripes", "text", "white", "black"):
    w, h, n, rows = png(f"{sys.argv[1]}/{theme}-{pattern}-bare.png"); out = []
    # Same label bounds in physical pixels at 1.5x, including part of each refracting rim.
    for name, (x0, y0, x1, y1) in {"bar": (74, 50, 1846, 85), "sheet": (114, 189, 846, 771)}.items():
        ys = [Y(*rows[y][x * n:x * n + 3]) for y in range(y0, y1) for x in range(x0, x1)]
        worst = [min(ratio(hexY(i), min(ys)), ratio(hexY(i), max(ys))) for i in inks[theme]]
        ok = worst[0] >= 7 and worst[1] >= 4.5; bad += not ok
        out.append(f"{name} {worst[0]:.2f} / {worst[1]:.2f}{'' if ok else '  FAIL'}")
    print(f"{theme:5} {pattern:8} worst primary / secondary:  " + "   ".join(out))
sys.exit(bad > 0)
