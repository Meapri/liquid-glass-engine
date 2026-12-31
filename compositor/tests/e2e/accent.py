"""accent.py chrome|sidebar light|dark   compares NAME-THEME-before.png and -after.png in /tmp/out.
   accent.py same A B                    both pictures are equal to the pixel"""
import os, struct, sys, zlib
args = sys.argv[1:]
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "contrast.py")).read().split("inks = {")[0])
O = "/tmp/out/"
S = 1.5
if args[0] == "same":
    (w, h, n, a), (_, _, _, b) = png(O + args[1] + ".png"), png(O + args[2] + ".png")
    bad = sum(a[y][x * n + k] != b[y][x * n + k] for y in range(h) if a[y] != b[y] for x in range(w) for k in range(3))
    print(f"    {bad} channels differ"); sys.exit(bad > 0)
w, h, n, before = png(f"{O}{args[0]}-{args[1]}-before.png"); _, _, _, after = png(f"{O}{args[0]}-{args[1]}-after.png")
X, Y0, W, H = [round(v * S) for v in (80, 56, 1120, 690)] # the window
card = (X, Y0, X + W, Y0 + round(84 * S)) if args[0] == "chrome" else (X, Y0, X + round(220 * S), Y0 + H)
px = lambda r, x, y: tuple(r[y][x * n:x * n + 3])
outside = 0
for y in range(h):
    if before[y] == after[y]: continue
    for x in range(w):
        if not (card[0] <= x < card[2] and card[1] <= y < card[3]): outside += px(before, x, y) != px(after, x, y)
# Ink is what stands out from the flat color around it, on the untouched picture.
flat = {}
for y in range(card[1] + 6, card[3] - 6):
    for x in range(card[0] + 24, card[2] - 24):
        c = px(before, x, y); flat[c] = flat.get(c, 0) + 1
moved = [0, 0]; low = []; ink_kept = [0, 0]
dark = args[1] == "dark"
extreme = max if dark else min
strongest = extreme((Y(*c) for c in flat), default=0)
common = [c for c in sorted(flat, key=flat.get, reverse=True) if ratio(Y(*c), strongest) > 3][:3]
for y in range(card[1] + 8, card[3] - 8):
    for x in range(card[0] + 24, card[2] - 24):
        b, a = px(before, x, y), px(after, x, y)
        if b in common: moved[0] += sum(abs(i - j) for i, j in zip(a, b)) / 3; moved[1] += 1
        if abs(Y(*b) - strongest) < 0.001: # the core of a letter in primary ink
            ink_kept[1] += 1; ink_kept[0] += max(abs(i - j) for i, j in zip(a, b)) <= 2
            for dx in (-5, 5): # against the glass beside it
                if px(before, x + dx, y) in common: low.append(ratio(Y(*a), Y(*px(after, x + dx, y))))
low.sort(); shift = moved[0] / max(moved[1], 1)
print(f"    flat bar {shift:.1f}/255 from its old color, ink kept {100 * ink_kept[0] / max(ink_kept[1], 1):.1f}% of {ink_kept[1]} px, contrast worst {low[0]:.2f} median {low[len(low) // 2]:.2f}, {outside} px differ outside the bar")
sys.exit(not (shift > 8 and low[0] >= 4.5 and ink_kept[0] >= 0.99 * ink_kept[1] and outside == 0))
