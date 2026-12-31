"""Pictures of an application with glass of its own, see xdg-protocol.sh. All in /tmp/out, boxes in points: x,y,w,h
   guest.py cards   WITH WITHOUT BOX...   the glass changes its cards and nothing else, least of all beyond the window's corners
   guest.py within  A B BOX...            A and B are equal outside the boxes, and not inside
   guest.py same    A B                   equal to the pixel
   guest.py follow  PICTURE...            over a red screen: the sidebar is glass up to the content, whatever its width
   guest.py over    BAR CLEAR             a bar 40 % opaque lies on the very glass that shows below a clear one"""
import os, sys
args = sys.argv[1:]
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "contrast.py")).read().split("inks = {")[0])
O, S = "/tmp/out/", 1.5
W = [round(v * S) for v in (80, 56, 80 + 1120, 56 + 690)] # the window
R, P = 14 * S - 1, 2.8 # its corners, as Hyprland draws them
load = lambda name: png(f"{O}{name}.png")
def boxes(texts): return [(round(x * S), round(y * S), round((x + w) * S), round((y + h) * S)) for x, y, w, h in (map(float, t.split(",")) for t in texts)]
def differ(a, b, n, w, y): # the columns
    if a[y] == b[y]: return []
    return [x for x in range(w) if a[y][x * n:x * n + 3] != b[y][x * n:x * n + 3]]
def beyond(x, y): # px outside the window's outline
    dx = max(W[0] + R - x - .5, x + .5 - W[2] + R, 0); dy = max(W[1] + R - y - .5, y + .5 - W[3] + R, 0)
    return (dx ** P + dy ** P) ** (1 / P) - R if dx or dy else -R
if args[0] == "same" and open(f"{O}{args[1]}.png", "rb").read() == open(f"{O}{args[2]}.png", "rb").read():
    print("    0 px differ"); sys.exit()
if args[0] in ("cards", "within", "same"):
    (w, h, n, a), (_, _, _, b) = load(args[1]), load(args[2])
    cards = boxes(args[3:]); inside = outside = leaked = 0
    for y in range(h):
        for x in differ(a, b, n, w, y):
            if any(c[0] <= x < c[2] and c[1] <= y < c[3] for c in cards): inside += 1
            else: outside += 1
            leaked += args[0] == "cards" and beyond(x, y) > 1
    area = sum((c[2] - c[0]) * (c[3] - c[1]) for c in cards)
    print(f"    {outside} px differ outside the glass, {leaked} beyond the window's corners, {100 * inside / max(area, 1):.1f}% of the glass differs")
    sys.exit(bool(outside or leaked or (cards and inside < (.75 if args[0] == "cards" else .3) * area)))
if args[0] == "follow":
    bad = 0; widths = []
    for name in args[1:]:
        w, h, n, a = load(name)
        for y in (round(420 * S), round(600 * S), round(660 * S)):
            row = [tuple(a[y][x * n:x * n + 3]) for x in range(W[0], W[2])]
            edge = row.index((0x2b, 0x5c, 0x8a)) # the first pixel of the content
            bad += sum(c == (255, 0, 0) for c in row[:edge - 1]) + sum(c != (0x2b, 0x5c, 0x8a) for c in row[edge:])
        widths.append(edge / S)
    print(f"    sidebar {', '.join(f'{v:.0f}' for v in widths)} points wide, {bad} px without glass or on the content")
    sys.exit(bool(bad))
if args[0] == "over":
    (w, h, n, a), (_, _, _, g) = load(args[1]), load(args[2])
    worst = count = ink = 0
    for y in range(W[1] + 2, W[1] + round(16 * S)):
        for x in range(W[0] + 24, W[2] - 24):
            count += 1
            for k in range(3): worst = max(worst, abs(a[y][x * n + k] - (.4 * 0x3c + .6 * g[y][x * n + k])))
    for i in range(6): # the middle of its buttons
        x, y = round((80 + 120 + i * 170) * S), round((56 + 60) * S)
        ink += tuple(a[y][x * n:x * n + 3]) == (0x8a, 0xb4, 0xf8)
    print(f"    {count} px of the bar within {worst:.1f}/255 of bar over glass, {ink} of 6 buttons keep their color")
    sys.exit(worst > 2 or ink < 6)
