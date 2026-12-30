"""Tests for lumen-palette and its system-theme hook. Run with `make test`.

Nothing here touches the live session: the CLI writes to a temporary HOME, and system-theme runs with
stubbed desktop commands and no session bus or Hyprland socket in its environment.
"""
import importlib.util
import json
import math
import os
import random
import re
import shutil
import statistics
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
CLI = HERE / "lumen_palette.py"
SYSTEM_THEME = Path(os.environ.get("SYSTEM_THEME", Path.home() / ".local/bin/system-theme"))
PRESETS = Path.home() / ".config/system-themes"
SILK_FRAME = HERE / "fixtures/silk-32x32.png"  # the 1024 sites sampled from light.png above dark.png
RENDERS = Path.home() / ".t3/scratch/2026-12-29-hi-this-linux-korean-input-03bbf1aa/wp"
SEED = "#6750a4"

spec = importlib.util.spec_from_file_location("lumen_palette", CLI)
lp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lp)

# Independent WCAG arithmetic, so the gate is not graded by its own code
def luminance(color):
    channels = [int(color[i:i+2], 16) / 255 for i in (1, 3, 5)]
    r, g, b = (x / 12.92 if x <= .04045 else ((x + .055) / 1.055) ** 2.4 for x in channels)
    return .2126*r + .7152*g + .0722*b


def contrast(a, b):
    hi, lo = sorted((luminance(a), luminance(b)), reverse=True)
    return (hi + .05) / (lo + .05)


def wheel():
    """Vivid sRGB seeds every 10 degrees of HCT hue."""
    return [lp.tone(h, 60, 55) for h in range(0, 360, 10)]


def reference():
    """The generator block as published in the design document."""
    doc = (ROOT / "docs/04-interaction-and-materialyou.md").read_text()
    code = {}
    exec(doc.split("```python\n")[1].split("```")[0], code)
    return code


class Case(unittest.TestCase):
    def assertReadable(self, pair, label=""):
        for mode in ("light", "dark"):
            p = pair[mode]
            for fg, bg, least in (
                    ("ink", "surface", 7), ("ink", "surfaceContainer", 7), ("ink", "tonal", 7),
                    ("secondary", "surface", 4.5), ("secondary", "surfaceContainer", 4.5),
                    ("onPrimary", "primary", 7), ("onTonal", "tonal", 7)):
                self.assertGreaterEqual(contrast(p[fg], p[bg]), least, f"{label} {mode} {fg}/{bg}")
            # A background sitting exactly on the guard still carries both inks
            a, b = luminance(p["ink"]) + .05, luminance(p["secondary"]) + .05
            edge = p["guard"] + .05
            self.assertTrue(0 < p["guard"] < 1, label)
            self.assertGreaterEqual(max(a, edge) / min(a, edge), 7, label)
            self.assertGreaterEqual(max(b, edge) / min(b, edge), 4.5, label)
            self.assertGreater(1 - p["guard"] - .10 if mode == "light" else p["guard"] - .03, 0, label)
            self.assertEqual(len(p["sigma"]), 3)
            self.assertTrue(all(math.isfinite(s) and .01 <= s <= .07 for s in p["sigma"]), label)
            self.assertAlmostEqual(min(p["sigma"]), .01, msg=label)


class Engine(Case):
    def test_fixture_matches_engine_spec_and_document(self):
        qml = (ROOT / "qml/EngineSpec.qml").read_text()
        literal = qml.split("property var snapshot: (", 1)[1].split("})", 1)[0] + "}"
        expected = json.loads(re.sub(r"(\w+):", r'"\1":', literal))
        self.assertEqual(expected["seed"], SEED)
        pair = lp.palette(SEED)
        self.assertEqual(pair, {k: expected[k] for k in ("seed", "light", "dark")})
        doc = (ROOT / "docs/04-interaction-and-materialyou.md").read_text()
        rows = re.findall(r"^\| `(\w+)` \|.*?\| `(#\w{6})` \| `(#\w{6})` \|", doc, re.M)
        self.assertEqual(len(rows), 12)
        for role, light, dark in rows:
            self.assertEqual((pair["light"][role], pair["dark"][role]), (light, dark), role)

    def test_engine_equals_document_generator(self):
        ref, rng = reference(), random.Random(1)
        for _ in range(500):
            seed = "#%06x" % rng.randrange(1 << 24)
            self.assertEqual(lp.palette(seed), ref["palette"](seed))
            frame = rng.randbytes(4 * 40 * 37)
            self.assertEqual(lp.wallpaper_seed(frame, 37, 40, 148), ref["wallpaper_seed"](frame, 37, 40, 148))

    def test_published_cam16_values(self):
        for color, expected in (("#ff0000", (27.408, 113.358, 53.233)), ("#00ff00", (142.140, 108.410, 87.737)),
                                ("#0000ff", (282.788, 87.231, 32.303))):
            for got, want in zip(lp.hct(lp.linear(color)), expected):
                self.assertAlmostEqual(got, want, delta=.001)

    def test_hues_and_neutrals_are_readable(self):
        seeds = wheel()
        for want, seed in zip(range(0, 360, 10), seeds):
            hue = lp.hct(lp.linear(seed))[0]
            self.assertLess(abs((hue - want + 180) % 360 - 180), 2)
        for seed in seeds + ["#808080", "#ffffff", "#000000", lp.SILK]:
            pair = lp.palette(seed)
            lp.gate(pair)
            self.assertReadable(pair, seed)

    def test_random_seeds_are_readable(self):
        rng = random.Random(813)
        for _ in range(1000):
            pair = lp.palette("#%06x" % rng.randrange(1 << 24))
            lp.gate(pair)
            self.assertReadable(pair, pair["seed"])

    def test_gate_rejects_each_broken_role(self):
        for mode in ("light", "dark"):
            for role, value in (("ink", "#808080"), ("secondary", "#808080"), ("primary", "#808080"),
                                ("tonal", "#808080"), ("surface", "#808080"), ("surfaceContainer", "#808080"),
                                ("guard", 0.), ("guard", 1.), ("guard", math.nan), ("sigma", [.01, .01, math.nan])):
                pair = lp.palette(SEED)
                pair[mode][role] = value
                with self.assertRaises(lp.GateError, msg=f"{mode} {role}={value}"):
                    lp.gate(pair)

    def test_solver_latency(self):
        for label, seeds in ((SEED, [SEED]), ("36 hues", wheel())):
            samples = []
            for i in range(1025):
                start = time.perf_counter()
                lp.gate(lp.palette(seeds[i % len(seeds)]))
                samples.append((time.perf_counter() - start) * 1e3)
            cuts = statistics.quantiles(samples[25:], n=100)
            print(f"\n  solver + gate, {label}: p50 {cuts[49]:.3f} ms, p95 {cuts[94]:.3f} ms", end="")
            self.assertLess(cuts[94], 5)


class Sandbox(Case):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.home = Path(directory.name)
        self.state = self.home / ".local/state"
        self.state.mkdir(parents=True)
        self.out = self.state / "lumen-palette.json"

    def cli(self, *args, code=0, path="/usr/bin"):
        done = subprocess.run([CLI, *args], env={"HOME": str(self.home), "PATH": path},
                              capture_output=True, text=True)
        self.assertEqual(done.returncode, code, done.stderr)
        return done.stderr

    def snapshot(self):
        data = json.loads(self.out.read_text())
        self.assertEqual(list(data), ["schema", "revision", "mode", "seed", "source", "light", "dark"])
        self.assertEqual(data["schema"], 1)
        self.assertTrue(0 < int(data["revision"]) < 1 << 64)
        self.assertReadable(data)
        self.assertEqual({k: data[k] for k in ("seed", "light", "dark")}, lp.palette(data["seed"]))
        self.assertEqual([p.name for p in self.state.glob("*.tmp")], [])
        return data


class Cli(Sandbox):
    def test_seed_and_modes(self):
        for mode in ("light", "dark"):
            self.cli("--mode", mode, "--seed", "#6750A4")
            data = self.snapshot()
            self.assertEqual((data["mode"], data["seed"], data["source"]), (mode, SEED, "pinned"))

    def test_auto_precedence(self):
        def chosen():
            self.cli("--mode", "dark")
            return tuple(self.snapshot()[k] for k in ("seed", "source"))
        self.assertEqual(chosen(), (lp.SILK, "default"))
        shutil.copy(SILK_FRAME, self.home / "paper one.png")
        (self.state / "lumen-wallpaper").write_text("~/paper one.png\n")
        self.assertEqual(chosen(), (lp.SILK, "wallpaper"))
        (self.state / "lumen-seed").write_text("#FF0099\n")
        self.assertEqual(chosen(), ("#ff0099", "pinned"))
        (self.state / "lumen-seed").write_text("hot pink\n")
        self.assertEqual(chosen(), (lp.SILK, "wallpaper"))
        (self.state / "lumen-wallpaper").write_text("/nowhere.png\n")
        self.assertEqual(chosen(), (lp.SILK, "default"))

    def test_bad_input_never_disturbs_the_last_palette(self):
        self.cli("--mode", "light")
        before = self.out.read_bytes()
        for args in ((), ("--mode", "blue"), ("--mode", "light", "--seed", "red"), ("--mode", "light", "--seed"),
                     ("--mode", "light", "--seed", SEED, "--auto"), ("--mode", "light", "--what")):
            self.cli(*args, code=2)
        self.cli("--mode", "light", "--out", "/proc/nope/x.json", code=1)
        self.assertEqual(self.out.read_bytes(), before)

    def test_undecodable_images_fall_back(self):
        whole = SILK_FRAME.read_bytes()
        for name, data in (("cut.png", whole[:len(whole) // 2]), ("text.png", b"hello\n" * 99), ("empty.jpg", b"")):
            (self.home / name).write_bytes(data)
            self.assertIn("default seed", self.cli("--mode", "light", "--image", str(self.home / name)))
            self.assertEqual(self.snapshot()["source"], "default")

    def test_revision_rises_across_loss_corruption_and_races(self):
        seen = []
        for damage in (None, None, "missing", "{ broken", '{"revision": "99999999999999999999999"}'):
            if damage == "missing":
                self.out.unlink()
            elif damage:
                self.out.write_text(damage)
            self.cli("--mode", "light")
            seen.append(int(self.snapshot()["revision"]))
        self.assertEqual(seen, sorted(set(seen)))
        env = {"HOME": str(self.home), "PATH": "/usr/bin"}
        racers = [subprocess.Popen([CLI, "--mode", "dark"], env=env) for _ in range(12)]
        self.assertEqual([r.wait() for r in racers], [0] * 12)
        self.assertGreaterEqual(int(self.snapshot()["revision"]), seen[-1] + 12)

    def test_decoders_agree_on_png_jpeg_webp(self):
        want = lp.hct(lp.linear(lp.SILK))
        big = ["-vf", "scale=640:640:flags=neighbor"]  # every sampled cell becomes a flat 20 px block
        for name, extra in (("a.png", []), ("a.jpg", ["-q:v", "2"]), ("a.webp", ["-lossless", "1"])):
            path = str(self.home / name)
            subprocess.run(["ffmpeg", "-v", "error", "-i", SILK_FRAME, *big, *extra, path], check=True)
            for decoder in (lp.decode_pixbuf, lp.decode_ffmpeg):
                h, c, _ = lp.hct(lp.linear(lp.wallpaper_seed(decoder(path), 32, 32, 128)))
                self.assertLess(abs(h - want[0]), 4, (name, decoder.__name__))
                self.assertLess(abs(c - want[1]), 4, (name, decoder.__name__))

    def test_silk_seed_comes_from_the_wallpaper(self):
        self.assertEqual(lp.image_seed(str(SILK_FRAME)), lp.SILK)
        light, dark = RENDERS / "light.png", RENDERS / "dark.png"
        if not (light.exists() and dark.exists()):
            self.skipTest("wallpaper renders are gone")
        pam = subprocess.run(["ffmpeg", "-v", "error", "-i", light, "-i", dark, "-filter_complex", "vstack",
                              "-pix_fmt", "rgba", "-f", "rawvideo", "-"], capture_output=True, check=True).stdout
        self.assertEqual(lp.wallpaper_seed(pam, 1920, 2400, 7680), lp.SILK)
        for image in (light, dark):
            self.cli("--mode", "light", "--image", str(image))
            data = self.snapshot()
            self.assertEqual(data["source"], "wallpaper")
            print(f"\n  {image.name}: seed {data['seed']}", end="")

    def test_command_latency(self):
        samples = []
        for _ in range(60):
            start = time.perf_counter()
            subprocess.run([CLI, "--mode", "light"], env={"HOME": str(self.home)}, check=True)
            samples.append((time.perf_counter() - start) * 1e3)
        cuts = statistics.quantiles(samples, n=100)
        print(f"\n  whole command: p50 {cuts[49]:.1f} ms, p95 {cuts[94]:.1f} ms", end="")
        self.assertLess(cuts[49], 25)


@unittest.skipUnless(SYSTEM_THEME.exists() and PRESETS.exists(), "system-theme is not installed here")
class SystemTheme(Sandbox):
    STUBS = ("gsettings", "hyprctl", "busctl", "pkill", "pgrep", "fcitx5", "systemctl", "dbus-send", "gdbus")

    def setUp(self):
        super().setUp()
        self.calls = self.home / "calls"
        stubs = self.home / "stubs"
        stubs.mkdir()
        for name in self.STUBS:
            (stubs / name).write_text(
                f'#!/bin/sh\nprintf "%s\\n" "{name} $*" >> "{self.calls}"\n'
                + ('[ -e "$HOME/fcitx-running" ]\n' if name == "pgrep" else "exit 0\n"))
            (stubs / name).chmod(0o755)
        shutil.copytree(PRESETS, self.home / ".config/system-themes")
        for gtk in ("gtk-3.0", "gtk-4.0"):
            (self.home / ".config" / gtk).mkdir()
            shutil.copy(Path.home() / ".config" / gtk / "settings.ini", self.home / ".config" / gtk)
        bin_ = self.home / ".local/bin"
        bin_.mkdir()
        shutil.copy(CLI, bin_ / "lumen-palette")
        self.env = {"HOME": str(self.home), "PATH": f"{stubs}:/usr/bin"}  # no bus, no Hyprland socket

    def switch(self, *args, code=0):
        self.calls.write_text("")
        done = subprocess.run([SYSTEM_THEME, *args], env=self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(done.returncode, code, done.stderr)
        for _ in range(50):  # the plugin nudge is sent in the background
            if code or args[0] == "get" or "hyprctl eval" in self.calls.read_text():
                break
            time.sleep(.02)
        return self.calls.read_text()

    def test_switching_updates_palette_and_keeps_everything_else(self):
        last = 0
        for args, mode in ((["light"], "light"), (["dark"], "dark"), (["toggle"], "light"), (["toggle"], "dark")):
            calls = self.switch(*args)
            data = self.snapshot()
            self.assertEqual((data["mode"], data["source"]), (mode, "default"))
            self.assertGreater(int(data["revision"]), last)
            last = int(data["revision"])
            self.assertEqual((self.state / "system-theme").read_text(), mode + "\n")
            for gtk in ("gtk-3.0", "gtk-4.0"):
                self.assertIn("gtk-decoration-layout=:\n", (self.home / ".config" / gtk / "settings.ini").read_text())
            presets = self.home / ".config/system-themes" / mode
            self.assertEqual((self.home / ".config/gtk-4.0/gtk.css").read_bytes(), (presets / "gtk4.css").read_bytes())
            self.assertNotIn("button-layout", calls)
            self.assertNotRegex(calls, r"(?m)^(fcitx5|busctl|systemctl|gdbus|dbus-send) ")
            self.assertIn("pgrep -x fcitx5\n", calls)
            self.assertIn("hyprctl reload\n", calls)
            self.assertIn("pkill -USR1 -x kitty\n", calls)

    def test_running_fcitx_is_only_asked_to_reload(self):
        (self.home / "fcitx-running").touch()
        calls = self.switch("dark")
        self.assertIn("busctl --user call org.fcitx.Fcitx5 /controller", calls)
        self.assertNotRegex(calls, r"(?m)^fcitx5 ")

    def test_get_changes_nothing(self):
        (self.state / "system-theme").write_text("dark\n")
        self.assertEqual(self.switch("get"), "")
        self.assertFalse(self.out.exists())

    def test_theme_survives_a_missing_or_broken_generator(self):
        generator = self.home / ".local/bin/lumen-palette"
        generator.write_text("#!/bin/sh\nexit 1\n")
        self.switch("light")
        generator.unlink()
        self.switch("dark")
        self.assertEqual((self.state / "system-theme").read_text(), "dark\n")

    def test_palette_source_is_remembered(self):
        def chosen():
            return tuple(self.snapshot()[k] for k in ("seed", "source"))
        self.switch("light", "--seed", "#ff0099")
        self.assertEqual(chosen(), ("#ff0099", "pinned"))
        self.switch("dark")
        self.assertEqual(chosen(), ("#ff0099", "pinned"))
        self.switch("dark", "--wallpaper", str(SILK_FRAME))
        self.assertEqual(chosen(), (lp.SILK, "wallpaper"))
        self.switch("light", "--auto")
        self.assertEqual(chosen(), (lp.SILK, "default"))
        before = self.out.read_bytes()
        for bad in (("--seed", "pink"), ("--seed",), ("--wallpaper", "/nowhere"), ("--what",), ("--auto", "x")):
            self.assertEqual(self.switch("dark", *bad, code=1), "")
        self.assertEqual(self.out.read_bytes(), before)
        self.assertEqual((self.state / "system-theme").read_text(), "light\n")


if __name__ == "__main__":
    unittest.main(verbosity=2)
