#!/usr/bin/python3 -IS
"""lumen-palette: one seed -> validated light + dark Material You palettes for LumenGlass.

Usage: lumen-palette --mode light|dark [--seed #RRGGBB | --image FILE | --auto] [--out FILE]

--auto (default) takes the first usable of
  ~/.local/state/lumen-seed       pinned #RRGGBB
  ~/.local/state/lumen-wallpaper  path of a wallpaper image
  the built-in silk wallpaper's own seed
Publishes ~/.local/state/lumen-palette.json by atomic rename, and only if both modes pass
the contrast gate. Exit: 0 published, 1 not published (previous file untouched), 2 usage.
"""
# Runs on every theme switch, so start-up counts: heavier modules (ctypes, subprocess) are imported
# only when an image has to be decoded, and argparse/json/re are avoided altogether.
import math as m
import os
import sys

# Dominant colour of quickshell's Wallpaper.qml: wallpaper_seed() over its light and dark paintings
# stacked in one frame, so both modes share a seed. test_palette.py re-derives it.
SILK = "#28334d"


# --- Engine: verbatim from docs/04-interaction-and-materialyou.md, "Generator" -------------------
# Linear sRGB on [0,1] -> discounted CAT16 responses, and the inverse.
M = ((.12008335687845, .23896944921709, .02795742885861),
     (.05891086651376, .29785502573439, .03270666104008),
     (.01014669249164, .05364214359187, .32979401770712))
I = ((13.73219870959, -11.00425119075, -.07278681089),
     (-2.71815969078, 5.59658046594, -.32460474828),
     (.01962289960, -.57173814539, 3.08723319781))
W, Z, G, E = 29.48218282332, 1.317327002254, .883452567041, 977.806904275

def decode(x):
    return x / 12.92 if x <= .04045 else ((x + .055) / 1.055)**2.4

def encode(x):
    u = 12.92*x if x <= .0031308 else 1.055*x**(1/2.4) - .055
    return min(255, max(0, int(255*u + .5)))

def linear(hexcolor):
    return tuple(decode(c / 255) for c in bytes.fromhex(hexcolor[1:]))

def Y(rgb):
    r, g, b = rgb
    return .2126*r + .7152*g + .0722*b

def hct(rgb):
    r, g, b = rgb
    if r == g == b == 0:
        return 0., 0., 0.
    l, n, s = (400 / (1 + 27.13 / (a*r+d*g+e*b)**.42)
               for a, d, e in M)
    u, v = l - n + (s-n)/11, (l+n-2*s)/9
    h = m.atan2(v, u)
    j = ((2*l+n+.05*s) / W)**Z
    k = E*(3.8+m.cos(h+2))*m.hypot(u, v) / (l+n+1.05*s+.305)
    y = Y(rgb)
    t = 116*y**(1/3)-16 if y > (6/29)**3 else y*24389/27
    return m.degrees(h) % 360, G*m.sqrt(j)*k**.9, t

def tone(h, c, t):
    y = ((t+16)/116)**3 if t > 8 else 27*t/24389
    theta = m.radians(h)
    x, z = m.cos(theta), m.sin(theta)
    eccentricity = E*(3.8 + m.cos(theta+2))
    dl, dn, ds = (451*x+288*z)/1403, (-891*x-261*z)/1403, (-220*x-6300*z)/1403
    (ir, ig, ib), (jr, jg, jb), (kr, kg, kb) = I

    def solve(chroma):
        j = m.sqrt(y)
        for _ in range(9):
            p = W * j**(1/Z)
            k = (chroma / (G*m.sqrt(j)))**(1/.9)
            radius = (p+.305)*k / (eccentricity + k*(11*x+108*z)/23)
            q = p/3.05
            l, n, s = q + radius*dl, q + radius*dn, q + radius*ds
            if min(l, n, s) < 0:
                return None
            a = (27.13*l/(400-l))**(1/.42)
            b = (27.13*n/(400-n))**(1/.42)
            d = (27.13*s/(400-s))**(1/.42)
            rgb = ir*a+ig*b+ib*d, jr*a+jg*b+jb*d, kr*a+kg*b+kb*d
            actual = Y(rgb)
            if actual <= 0:
                return None
            if abs(actual-y) < 1e-8:
                return rgb if min(rgb) >= -1e-7 and max(rgb) <= 1.0000001 else None
            j *= m.sqrt(y / actual)
        return None

    rgb = solve(c) if c > 0 and 0 < t < 100 else None
    if rgb is None and c > 0 and 0 < t < 100:
        lo, hi = 0., c
        for _ in range(14):
            mid = (lo+hi)/2
            trial = solve(mid)
            if trial is None:
                hi = mid
            else:
                lo, rgb = mid, trial
    return "#" + bytes(encode(v) for v in (rgb or (y, y, y))).hex()

DEFAULT = "#6750a4"

def wallpaper_seed(rgba, width, height, stride):
    data = memoryview(rgba).cast("B")
    if width < 1 or height < 1 or stride < 4*width or len(data) < stride*height:
        raise ValueError("invalid RGBA8 frame")
    bins = {}
    offsets = [4*((2*i+1)*width//64) for i in range(32)]
    for j in range(32):
        row = ((2*j+1)*height//64)*stride
        for offset in offsets:
            o = row + offset
            if data[o+3] < 224:
                continue
            r, g, b = data[o], data[o+1], data[o+2]
            key = (r>>5)*64 + (g>>5)*8 + (b>>5)
            cell = bins.get(key)
            if cell is None:
                cell = bins[key] = [0, 0, 0, 0]
            cell[0] += 1
            cell[1] += r
            cell[2] += g
            cell[3] += b
    choices = []
    for key in sorted(bins, key=lambda k: (-bins[k][0], k))[:24]:
        count, *sums = bins[key]
        if count < 4:
            continue
        seed = "#" + bytes((u+count//2)//count for u in sums).hex()
        _, c, t = hct(linear(seed))
        if c >= 8 and 12 <= t <= 92:
            score = count**.7 * (.42 + min(c, 60)/60) * (1-abs(t-55)/100)
            choices.append((score, -key, seed))
    return max(choices, default=(0, 0, DEFAULT))[2]

def palette(seed):
    if len(seed) != 7 or seed[0] != "#" or len(bytes.fromhex(seed[1:])) != 3:
        raise ValueError("expected #RRGGBB")
    h, c, _ = hct(linear(seed))
    if c < 8:
        h, accent = 285., 24.
    else:
        accent = min(52., max(32., .72*c+8))
    roles = { # hue offset, chroma, light tone, dark tone
        "surface": (0, 4, 98, 6), "surfaceContainer": (0, 7, 96, 10),
        "ink": (0, 5, 6, 98), "secondary": (0, 7, 26, 84),
        "primary": (0, accent, 34, 82), "onPrimary": (0, 4, 98, 8),
        "tonal": (0, 20, 89, 28), "onTonal": (0, 10, 12, 96),
        "outline": (0, 10, 46, 63), "absorption": (0, 8, 78, 78),
        "rim": (0, 5, 96, 96), "caustic": (12, 14, 84, 84)
    }
    pair = {"seed": seed.lower(), "light": {}, "dark": {}}
    cache = {}
    for role, (offset, chroma, light, dark) in roles.items():
        for mode, t in (("light", light), ("dark", dark)):
            key = ((h+offset) % 360, chroma, t)
            if key not in cache:
                cache[key] = tone(*key)
            pair[mode][role] = cache[key]
    for mode in ("light", "dark"):
        p = pair[mode]
        ref = linear(p["absorption"])
        p["sigma"] = [round(.01+.06*(1-v/max(ref)), 8) for v in ref]
        a, b = (Y(linear(p[k]))+.05 for k in ("ink", "secondary"))
        p["guard"] = (max(7*a, 4.5*b)-.05+.006 if mode == "light"
                      else min(a/7, b/4.5)-.05-.006)
    return pair


# --- Contrast gate -------------------------------------------------------------------------------
def ratio(a, b):
    x, y = Y(linear(a)) + .05, Y(linear(b)) + .05
    return max(x, y) / min(x, y)


class GateError(ValueError):
    pass


def gate(pair):
    """Raise GateError unless both modes satisfy every contrast and optics bound."""
    pairs = [("onPrimary", "primary", 7), ("onTonal", "tonal", 7)]
    for ground in ("surface", "surfaceContainer", "tonal"):
        pairs += [("ink", ground, 7), ("secondary", ground, 4.5)]
    for mode, knee in (("light", .10), ("dark", .03)):  # shoulder widths from EngineSpec.qml
        p = pair[mode]
        for fg, bg, least in pairs:
            if not ratio(p[fg], p[bg]) >= least:
                raise GateError(f"{mode}: {fg} on {bg} is {ratio(p[fg], p[bg]):.3f}:1, needs {least}:1")
        g = p["guard"]
        if not (0 < g < 1 and (1 - g if mode == "light" else g) > knee):
            raise GateError(f"{mode}: guard {g} leaves no room for the {knee} shoulder")
        if len(p["sigma"]) != 3 or not all(.01 <= s <= .07 for s in p["sigma"]):
            raise GateError(f"{mode}: sigma {p['sigma']} outside [.01, .07]")


# --- Wallpaper decoding --------------------------------------------------------------------------
def sites(pixels, width, height, stride, channels):
    """The 32x32 cell centres wallpaper_seed() looks at, as a 32x32 RGBA8 frame of their own."""
    out = bytearray()
    for j in range(32):
        row = (2*j+1)*height//64 * stride
        for i in range(32):
            o = row + channels*((2*i+1)*width//64)
            out += bytes(pixels[o:o+3]) + (bytes(pixels[o+3:o+4]) if channels == 4 else b"\xff")
    return out


def decode_pixbuf(path):
    import ctypes as c
    lib = c.CDLL("libgdk_pixbuf-2.0.so.0")

    def call(name, result, *args):
        f = getattr(lib, "gdk_pixbuf_" + name)
        f.restype = result
        return f(*args)

    raw = call("new_from_file", c.c_void_p, os.fsencode(path), None)
    if not raw:
        raise ValueError("GdkPixbuf cannot decode it")
    # The process exits right after this, so the pixbufs are never unreferenced
    pix = c.c_void_p(call("apply_embedded_orientation", c.c_void_p, c.c_void_p(raw)) or raw)
    width, height, stride, channels, bits = (
        call("get_" + k, c.c_int, pix) for k in ("width", "height", "rowstride", "n_channels", "bits_per_sample"))
    if bits != 8 or channels not in (3, 4):
        raise ValueError("unexpected pixel layout")
    size = (height-1)*stride + width*channels  # the last row may lack padding
    pixels = (c.c_ubyte * size).from_address(call("get_pixels", c.c_void_p, pix))
    return sites(pixels, width, height, stride, channels)


def decode_ffmpeg(path):
    import subprocess
    with open(path, "rb") as f:
        magic = f.read(12)
    # ffmpeg reads almost anything, plain text included, as some kind of picture
    if not (magic.startswith((b"\x89PNG\r\n\x1a\n", b"\xff\xd8\xff"))
            or magic[:4] == b"RIFF" and magic[8:] == b"WEBP"):
        raise ValueError("not a PNG, JPEG or WebP file")
    pam = subprocess.run(
        ["ffmpeg", "-v", "error", "-nostdin", "-xerror", "-err_detect", "explode", "-i", "file:" + path,
         "-frames:v", "1", "-pix_fmt", "rgba", "-c:v", "pam", "-f", "image2pipe", "-"],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=5, check=True).stdout
    head, found, pixels = pam.partition(b"ENDHDR\n")
    if not found:
        raise ValueError("ffmpeg cannot decode it")
    fields = dict(line.split(b" ", 1) for line in head.splitlines() if b" " in line)
    width, height = int(fields[b"WIDTH"]), int(fields[b"HEIGHT"])
    if len(pixels) < width*height*4:
        raise ValueError("truncated frame")
    return sites(pixels, width, height, width*4, 4)


def image_seed(path):
    if not os.path.isfile(path):
        raise ValueError("no such file")
    reasons = []
    for decoder in (decode_pixbuf, decode_ffmpeg):
        try:
            return wallpaper_seed(decoder(path), 32, 32, 128)
        except Exception as e:  # whatever a decoder trips over, the next one or the default takes over
            reasons.append(str(e))
    raise ValueError("; ".join(reasons))


# --- Seed choice ---------------------------------------------------------------------------------
def parse_seed(text):
    digits = text.strip().removeprefix("#").lower()
    if len(digits) != 6 or digits.strip("0123456789abcdef"):
        raise ValueError(f"expected #RRGGBB, got {text.strip()[:40]!r}")
    return "#" + digits


def warn(message):
    print("lumen-palette:", message, file=sys.stderr)


def from_image(path):
    try:
        return image_seed(path), "wallpaper"
    except ValueError as e:
        warn(f"{path}: {e}; using the default seed")
        return SILK, "default"


def note(name):
    """Contents of a one-line state file, or "" when it is absent or unreadable."""
    try:
        with open(os.path.join(STATE, name), encoding="utf-8", errors="surrogateescape") as f:
            return f.read(4200).strip()
    except OSError:
        return ""


def auto_seed():
    pinned = note("lumen-seed")
    if pinned:
        try:
            return parse_seed(pinned), "pinned"
        except ValueError as e:
            warn(f"lumen-seed ignored: {e}")
    wallpaper = note("lumen-wallpaper")
    if wallpaper:
        return from_image(os.path.join(HOME, os.path.expanduser(wallpaper)))
    return SILK, "default"


# --- Publication ---------------------------------------------------------------------------------
def next_revision(path):
    """A decimal string above the last one. Starting from the clock (ms) keeps it rising if the file is lost."""
    import time
    last = 0
    try:
        with open(path, encoding="utf-8") as f:
            digits = f.read(65536).partition('"revision": "')[2].partition('"')[0]
        if digits.isascii() and digits.isdigit() and len(digits) < 19:  # stays inside u64
            last = int(digits)
    except (OSError, ValueError):
        pass
    return str(max(last + 1, time.time_ns() // 1_000_000))


def render(pair, mode, source, revision):
    # Every value is a hex colour, a finite float or a fixed word: nothing needs JSON escaping
    def value(v):
        return "[" + ", ".join(map(repr, v)) + "]" if isinstance(v, list) else \
            f'"{v}"' if isinstance(v, str) else repr(v)
    top = "".join(f'  "{k}": {value(v)},\n' for k, v in (
        ("schema", 1), ("revision", revision), ("mode", mode), ("seed", pair["seed"]), ("source", source)))
    order = ("surface", "surfaceContainer", "ink", "secondary", "outline", "primary", "onPrimary",
             "tonal", "onTonal", "absorption", "rim", "caustic", "sigma", "guard")
    sides = ",\n".join(
        f'  "{side}": {{\n' + ",\n".join(f'    "{k}": {value(pair[side][k])}' for k in order) + "\n  }"
        for side in ("light", "dark"))
    return "{\n" + top + sides + "\n}\n"


def publish(path, pair, mode, source):
    import fcntl
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".lock", "w") as lock:  # one writer at a time: revisions and .tmp stay ours
        fcntl.flock(lock, fcntl.LOCK_EX)
        temporary = path + ".tmp"
        try:
            with open(temporary, "w", encoding="utf-8") as f:
                f.write(render(pair, mode, source, next_revision(path)))
                f.flush()
                os.fsync(f.fileno())
            os.replace(temporary, path)
        except BaseException:
            if os.path.exists(temporary):
                os.unlink(temporary)
            raise


def usage(message):
    warn(message)
    print(__doc__.split("\n\n")[1], file=sys.stderr)
    return 2


def main(argv):
    options = {}
    args = iter(argv)
    for arg in args:
        name, joined, value = arg.partition("=")
        if arg in ("-h", "--help"):
            print(__doc__.strip())
            return 0
        if arg == "--auto":
            value = ""
        elif name not in ("--mode", "--seed", "--image", "--out"):
            return usage(f"unknown argument {arg!r}")
        elif not joined:
            value = next(args, "")
        if name != "--auto" and not value:
            return usage(f"{name} needs a value")
        options[name] = value

    mode = options.get("--mode")
    if mode not in ("light", "dark"):
        return usage("--mode must be light or dark")
    if len(options.keys() & {"--seed", "--image", "--auto"}) > 1:
        return usage("--seed, --image and --auto exclude each other")
    try:
        if "--seed" in options:
            seed, source = parse_seed(options["--seed"]), "pinned"
        elif "--image" in options:
            seed, source = from_image(options["--image"])
        else:
            seed, source = auto_seed()
    except ValueError as e:
        return usage(str(e))

    try:
        pair = palette(seed)
        gate(pair)
        publish(os.path.abspath(options.get("--out") or os.path.join(STATE, "lumen-palette.json")),
                pair, mode, source)
    except (GateError, OSError) as e:
        warn(f"nothing published: {e}")
        return 1
    return 0


HOME = os.path.expanduser("~")
STATE = os.path.join(HOME, ".local/state")

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
