"""imgtool.py crop IN OUT X Y W H ZOOM | same A B | pixel IN X Y"""
import struct, sys, zlib, os
sys.argv, args = [sys.argv[0], "/nonexistent", "light"], sys.argv[1:]
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "contrast.py")).read().split("lin = [")[0]
exec(src)
if args[0] == "crop":
    w, h, n, rows = png(args[1]); x, y, cw, ch, z = map(int, args[3:8]); out = b""
    for r in rows[y:y + ch]:
        line = b"\0" + b"".join(bytes(r[i * n:i * n + 3]) * z for i in range(x, x + cw)); out += line * z
    c = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    open(args[2], "wb").write(b"\x89PNG\r\n\x1a\n" + c(b"IHDR", struct.pack(">IIBBBBB", cw * z, ch * z, 8, 2, 0, 0, 0)) + c(b"IDAT", zlib.compress(out)) + c(b"IEND", b""))
elif args[0] == "pixel":
    w, h, n, rows = png(args[1]); x, y = map(int, args[2:4]); print(*rows[y][x * n:x * n + 3])
else:
    w, h, n, a = png(args[1]); _, _, _, b = png(args[2]); count = worst = 0; box = [w, h, 0, 0]
    for y in range(h):
        if a[y] == b[y]: continue
        for x in range(w):
            d = max(abs(a[y][x * n + k] - b[y][x * n + k]) for k in range(3))
            if d: count += 1; worst = max(worst, d); box = [min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y)]
    print(f"{count} pixels differ, worst {worst}/255" + (f", box {box}" if count else ""))
    sys.exit(worst > int(args[3]) if len(args) > 3 else count > 0)
