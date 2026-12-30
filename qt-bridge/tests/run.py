#!/usr/bin/env python3
"""End-to-end tests: real /usr/bin/quickshell against tests/mock_compositor.cpp."""
import json, os, pathlib, queue, shutil, struct, subprocess, sys, tempfile, threading, time
from concurrent.futures import ThreadPoolExecutor

HERE = pathlib.Path(__file__).resolve().parent
BUILD = HERE.parent / "build"
QS = "/usr/bin/quickshell"
PREPARE, ACTIVATE, CLEAR = 0, 1, 2
failures = 0


def check(name, ok, detail=""):
    global failures
    failures += not ok
    print(f"  {'ok  ' if ok else 'FAIL'} {name}" + (f"  [{detail}]" if detail or not ok else ""), flush=True)


class Session:
    """One mock compositor plus one quickshell, both in a private runtime directory."""

    def __init__(self, config, glass=True, import_path=True, env=None):
        self.dir = pathlib.Path(tempfile.mkdtemp(prefix="lumen-"))
        self.config = self.dir / "config"
        shutil.copytree(HERE / "configs" / config, self.config)
        shutil.copytree(BUILD / "LumenGlass", self.config / "LumenGlass")
        shell = self.config / "shell.qml"
        shell.write_text(shell.read_text().replace("@CONFIG@", str(self.config)))
        keep = ("PATH", "HOME", "LANG", "USER")
        self.env = {k: os.environ[k] for k in keep if k in os.environ} | {
            "XDG_RUNTIME_DIR": str(self.dir), "XDG_CACHE_HOME": str(self.dir / "cache"),
            "WAYLAND_DISPLAY": "mock-0", "QT_QPA_PLATFORM": "wayland", "LIBGL_ALWAYS_SOFTWARE": "1",
            "NO_COLOR": "1", **(env or {})}
        self.env |= {k: v for k, v in os.environ.items() if k in ("LD_PRELOAD", "ASAN_OPTIONS", "UBSAN_OPTIONS")}
        if import_path:
            self.env["QML_IMPORT_PATH"] = str(self.config)
        self.events, self.lines = [], queue.Queue()
        self.mock = subprocess.Popen([BUILD / "mock_compositor", "mock-0", "on" if glass else "off"], env=self.env,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        threading.Thread(target=self._read, daemon=True).start()
        self.wait(lambda: any(e["ev"] == "ready" for e in self.events), "mock ready")
        self.out = open(self.dir / "qs.log", "w+")
        self.qs = subprocess.Popen([QS, "-p", str(self.config)], env=self.env, stdout=self.out, stderr=subprocess.STDOUT)

    def _read(self):
        for line in self.mock.stdout:
            self.events.append(json.loads(line))

    def wait(self, cond, what, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            if value := cond():
                return value
            time.sleep(0.01)
        print(f"  (timeout: {what})\n{self.log()[-2000:]}")
        return None

    def settle(self, quiet=0.4, timeout=10):
        """Wait until the client has been silent for a while."""
        end = time.time() + timeout
        while time.time() < end:
            n = len(self.events)
            time.sleep(quiet)
            if len(self.events) == n:
                return
        print("  (never settled)")

    def cmd(self, line):
        self.mock.stdin.write(line + "\n")
        self.mock.stdin.flush()
        self.wait(lambda: any(e["ev"] == "cmd" and e["line"] == line for e in self.events[-200:]), line)

    def ipc(self, *args):
        r = subprocess.run([QS, "ipc", "--pid", str(self.qs.pid), "call", "t", *args], env=self.env, capture_output=True, text=True)
        if r.returncode:
            print("  ipc error:", r.stdout, r.stderr)
        return r.stdout.strip()

    def js(self, code):
        return self.ipc("run", code)

    def state(self):
        return json.loads(self.ipc("state") or "{}")

    def step(self, action):
        """Run action, settle, and return only the events it caused."""
        n = len(self.events)
        action()
        self.settle()
        return self.events[n:]

    def log(self):
        return (self.dir / "qs.log").read_text()

    def warnings(self):
        # Quickshell prints the first one about its own package, with or without the plugin.
        return [l for l in self.log().splitlines() if "Quickshell was built against Qt" not in l and any(w in l for w in ("WARN", "ERROR", "FATAL", "rror:", "CRIT"))]

    def alive(self):
        return self.qs.poll() is None

    def close(self):
        code = None
        if self.alive():
            self.qs.terminate()
            code = self.qs.wait(5)
        self.mock.stdin.close()
        self.mock.wait(5)
        shutil.rmtree(self.dir, ignore_errors=True)
        return code


def replaces(events):
    return [e for e in events if e["ev"] == "replace"]


def decode(event):
    raw = bytes.fromhex(event["cards"])
    assert len(raw) % 32 == 0
    return list(struct.iter_unpack("<I6iI", raw))


def framed(events, i):
    """The replace at i is preceded by set_profile requests and then a wl_surface.frame."""
    s = events[i]["s"]
    own = [e for e in events[:i] if e["s"] == s]
    while own and own[-1]["ev"] == "set_profile":
        own.pop()
    return bool(own) and own[-1]["ev"] == "frame"


def commit_after(events, i):
    return next((e for e in events[i:] if e["ev"] == "commit" and e["s"] == events[i]["s"]), None)


def test_imports():
    print("import resolution in the real quickshell")
    result = {}
    for name, config, path in (("import LumenGlass, no env", "import", False),
                               ("import LumenGlass, QML_IMPORT_PATH", "import", True),
                               ("import LumenGlass, pragma Env", "importpragma", False),
                               ("import qs.LumenGlass, no env", "importqs", False),
                               ('import "LumenGlass", no env', "importdir", False)):
        s = Session(config, import_path=path)
        s.wait(lambda: "LOADED" in s.log() or "Failed to load" in s.log(), name)
        time.sleep(0.2)
        loaded = "LOADED" in s.log()
        why = next((l.strip() for l in s.log().splitlines() if "LumenGlass" in l and "LOADED" not in l and ".qml" in l), "")
        print(f"  {'loads      ' if loaded else 'DOES NOT  '} {name}  warnings={len(s.warnings())} {'' if loaded else why}")
        result[name] = loaded and not s.warnings()
        s.close()
    check("QML_IMPORT_PATH loads with 0 warnings", result["import LumenGlass, QML_IMPORT_PATH"])
    check("pragma Env loads with 0 warnings", result["import LumenGlass, pragma Env"])


def wakeups(pid):
    total = {}
    for task in pathlib.Path(f"/proc/{pid}/task").iterdir():
        fields = dict(l.split(":", 1) for l in (task / "status").read_text().splitlines() if ":" in l)
        total[task.name + " " + fields["Name"].strip()] = int(fields["voluntary_ctxt_switches"]) + int(fields["nonvoluntary_ctxt_switches"])
    return total


def rest(s, seconds=3):
    n, before = len(s.events), wakeups(s.qs.pid)
    time.sleep(seconds)
    after = wakeups(s.qs.pid)
    return s.events[n:], {k: v - before.get(k, 0) for k, v in after.items() if v != before.get(k, 0)}


def activated(loop, **env):
    s = Session("bridge", env={"QSG_RENDER_LOOP": loop, **env})
    s.wait(lambda: any(e["phase"] == ACTIVATE for e in replaces(s.events)), "activate")
    s.settle()
    return s


def finish(s):
    """Invariants of the whole session, whatever the case did."""
    serials = {}
    for e in replaces(s.events):
        serials.setdefault(e["s"], []).append(e["serial"])
    check("serials strictly increase per surface", all(a < b for v in serials.values() for a, b in zip(v, v[1:])))
    marks = [framed(s.events, i) for i, e in enumerate(s.events) if e["ev"] == "replace"]
    check("every replace has its own marker", all(marks), len(marks))
    check("0 quickshell warnings", s.warnings() == [], s.warnings()[:3])
    check("clean exit", s.close() in (0, -15, 143))


def test_handshake(loop):
    s = activated(loop)
    ev = list(s.events)
    r = replaces(ev)
    check("prepare then activate, nothing else", [e["phase"] for e in r] == [PREPARE, ACTIVATE], [e["phase"] for e in r])
    st = s.state()
    check("QML state", st["available"] and st["active"] and st["status"] == "active" and st["count"] == 2 and st["a"] and st["b"]
          and st["error"] == "", st["log"])
    ida, idb = st["ids"]
    want = [(ida, 20 * 256, 20 * 256, 200 * 256, 100 * 256, 24 * 256, 1024, 2),
            (idb, int(240.5 * 256), 20 * 256, 120 * 256, 100 * 256, 24 * 256, 512, 0)]
    check("exact card records in paint order", decode(r[0]) == want and decode(r[1]) == want, r[1]["cards"][:64])
    check("surface size", (r[1]["w"], r[1]["h"]) == (800, 600))
    check("serials increase", [e["serial"] for e in r] == [1, 2])
    i, j = ev.index(r[0]), ev.index(r[1])
    prof = [(e["card"], e["profile"], e["palette"]) for e in ev[i + 1:j] if e["ev"] == "set_profile"]
    check("set_profile for every card", prof == [(ida, 1, ""), (idb, 0, "")], prof)
    check("frame marker directly before each request", framed(ev, i) and framed(ev, j))
    c0, c1 = commit_after(ev, i), commit_after(ev, j)
    check("both land on a Qt buffer commit", c0["kind"] == c1["kind"] == "buffer")
    check("prepare commit still paints the fallback", c0["pixel"] == "ffff0000", c0["pixel"])
    check("activate commit already omits it", c1["pixel"] == "00000000", c1["pixel"])
    between = [e["pixel"] for e in ev if e["ev"] == "commit" and e["kind"] == "buffer" and e["t"] < c1["t"]]
    check("no earlier commit omits it", set(between) == {"ffff0000"}, between)
    print(" at rest")
    quiet, woke = rest(s)
    check("0 requests and 0 frames in 3 s", quiet == [], quiet[:4])
    check("0 thread wakeups in 3 s", woke == {}, woke)
    finish(s)


def test_updates(loop):
    s = activated(loop)
    ev = s.step(lambda: s.js("a.x = 30"))
    r = replaces(ev)
    check("move: one activate", [e["phase"] for e in r] == [ACTIVATE] and decode(r[0])[0][1] == 30 * 256)
    check("move: marker and buffer commit", framed(ev, ev.index(r[0])) and commit_after(ev, ev.index(r[0]))["kind"] == "buffer")
    ev = s.step(lambda: s.js("a.x = 30; glass.syncNow(); glass.syncNow(); win.contentItem.opacity"))
    check("unchanged syncNow: 0 requests, 0 frames", ev == [], len(ev))
    ev = s.step(lambda: s.js("b.children[2].color = '#00ff00'"))
    check("repaint without geometry change: commits but no replace",
          any(e["ev"] == "commit" for e in ev) and not replaces(ev) and not [e for e in ev if e["ev"] == "set_profile"])
    ev = s.step(lambda: s.js("a.glassRegion.radius = 10; a.glassRegion.material = 2; a.glassRegion.lightMode = false; glass.paletteRevision = 'r2'"))
    r = replaces(ev)
    check("four property writes coalesce into one replace", len(r) == 1 and decode(r[0])[0][5:] == (2560, 1024, 1)
          and [(e["profile"], e["palette"]) for e in ev if e["ev"] == "set_profile"] == [(2, "r2"), (0, "r2")])
    ev = s.step(lambda: s.js("slide.start()"))
    r = replaces(ev)
    commits = [e for e in ev if e["ev"] == "commit"]
    check("animation: at most one replace per commit", 3 < len(r) <= len(commits), f"{len(r)} replaces, {len(commits)} commits")
    check("animation: consecutive lists differ", all(x["cards"] != y["cards"] for x, y in zip(r, r[1:])))
    check("animation: ends on the final position", decode(r[-1])[0][1] == 40 * 256)
    s.js("a.x = 20")
    s.settle()
    ev = s.step(lambda: s.js("stage.scale = 0.5; stage.transformOrigin = Item.TopLeft"))
    check("ancestor transform scales box and radius", decode(replaces(ev)[-1])[0][1:6] == (2560, 2560, 25600, 12800, 1280))
    finish(s)


def test_membership(loop):
    s = activated(loop)
    ida, idb = s.state()["ids"]
    # Per-card opacity: fading card stays active with exact invAlpha in word 7 bits 8..15.
    for alpha in (0.05, 0.5, 1.0, 0.5):
        ev = s.step(lambda a=alpha: s.js(f"b.opacity = {a}"))
        st = s.state()
        r = replaces(ev)
        cards = decode(r[-1]) if r else []
        inv = round((1.0 - alpha) * 255.0)
        word7 = cards[1][7] if len(cards) == 2 else -1
        check(f"fading card at opacity={alpha} stays active with invAlpha={inv}",
              len(cards) == 2 and st["a"] and st["b"] and st["active"]
              and (word7 & 0xff) == 0 and ((word7 >> 8) & 0xff) == inv and (word7 >> 16) == 0,
              f"word7={word7:#x} st={st}")
    ev = s.step(lambda: s.js("b.opacity = 0.0"))
    st = s.state()
    check("fully transparent card (opacity=0) leaves, the other stays",
          len(decode(replaces(ev)[-1])) == 1 and st["a"] and not st["b"] and st["active"])
    # Continuous fade-in animation from 0.05 -> 1.0 keeps card active and decreases invAlpha to 0.
    ev = s.step(lambda: s.js("fadeIn.start()"))
    r = replaces(ev)
    invs = [((decode(e)[1][7] >> 8) & 0xff) for e in r if len(decode(e)) == 2]
    check("fade-in animation: continuous invAlpha ramp to 0 while active",
          len(invs) >= 3 and invs[0] > invs[-1] == 0 and s.state()["b"] and s.state()["active"], invs)
    # Continuous fade-out animation from 1.0 -> 0.0 ramps invAlpha upward, then drops b at <= 0.01.
    ev = s.step(lambda: s.js("fadeOut.start()"))
    r = replaces(ev)
    out_invs = [((decode(e)[1][7] >> 8) & 0xff) for e in r if len(decode(e)) == 2]
    check("fade-out animation: continuous invAlpha ramp up then clean removal",
          len(out_invs) >= 2 and out_invs[0] < out_invs[-1] and len(decode(r[-1])) == 1 and not s.state()["b"],
          f"invs={out_invs} final={len(decode(r[-1])) if r else 0}")
    quiet, woke = rest(s, seconds=2)
    check("0 requests and 0 wakeups at rest after fade", quiet == [] and woke == {}, f"ev={len(quiet)} woke={woke}")
    ev = s.step(lambda: s.js("b.opacity = 1; b.z = -1"))
    check("returns, now below: paint order follows z", [c[0] for c in decode(replaces(ev)[-1])] == [idb, ida])
    ev = s.step(lambda: s.js("a.rotation = 10"))
    check("rotated card falls back", [c[0] for c in decode(replaces(ev)[-1])] == [idb] and not s.state()["a"])
    s.js("a.rotation = 0; b.z = 0")
    s.settle()
    ev = s.step(lambda: s.js("var n = glass.registerCard(loose, 32, 0, false, false); n.cardId"))
    check("registerCard", len(decode(replaces(ev)[-1])) == 3 and decode(replaces(ev)[-1])[2][1:] == (5120, 51200, 16384, 16384, 8192, 512, 0))
    ev = s.step(lambda: s.js("glass.registerCard(loose, 16, 0, false, false)"))
    check("registerCard again updates in place", [len(decode(e)) for e in replaces(ev)] == [3] and decode(replaces(ev)[0])[2][5] == 4096)
    ev = s.step(lambda: s.js("loose.destroy()"))
    check("destroyed target unregisters", len(decode(replaces(ev)[-1])) == 2)
    finish(s)


def test_clear(loop):
    s = activated(loop)
    ev = s.step(lambda: s.js("a.visible = false; b.visible = false"))
    r = replaces(ev)
    check("all cards hidden: one empty clear", [(e["phase"], e["cards"]) for e in r] == [(CLEAR, "")] and s.state()["status"] == "idle")
    check("clear has no set_profile", not [e for e in ev if e["ev"] == "set_profile"])
    ev = s.step(lambda: s.js("a.visible = true; b.visible = true"))
    check("shown again: full handshake", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE] and s.state()["active"])
    ev = s.step(lambda: s.js("glass.enabled = false"))
    r = replaces(ev)
    check("enabled = false: clear on the frame that repaints the plate", [e["phase"] for e in r] == [CLEAR]
          and commit_after(ev, ev.index(r[0]))["pixel"] == "ffff0000" and s.state()["status"] == "idle")
    ev = s.step(lambda: s.js("glass.enabled = true"))
    check("enabled = true: handshake", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE])
    ev = s.step(lambda: s.js("glass.clear()"))
    check("clear(): stays cleared", [e["phase"] for e in replaces(ev)] == [CLEAR] and not s.state()["active"])
    ev = s.step(lambda: s.js("a.x = 25"))
    check("clear(): later moves send nothing", replaces(ev) == [])
    ev = s.step(lambda: s.js("a.x = 20; glass.syncNow()"))
    check("syncNow(): resumes", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE])
    finish(s)


def test_refusal(loop):
    s = activated(loop)
    ev = s.step(lambda: s.cmd("revoke 5"))
    st = s.state()
    check("revoked: fallback, no request", replaces(ev) == [] and st["status"] == "fallback" and not st["active"] and st["error"] == "revoked: revoked_config")
    painted = [e for e in ev if e["ev"] == "commit"]
    check("revoked: plate repainted within 2 frames", 1 <= len(painted) <= 2 and painted[0]["pixel"] == "ffff0000", len(painted))
    ev = s.step(lambda: s.js("slide.start()"))
    check("revoked: moving cards does not retry", replaces(ev) == [])
    ev = s.step(lambda: s.js("b.opacity = 0.5"))
    check("revoked: fading card invAlpha does not retry", replaces(ev) == [])
    s.js("a.x = 20; b.opacity = 1")
    s.settle()
    s.cmd("policy prepare reject")
    ev = s.step(lambda: s.js("glass.syncNow()"))
    check("rejected prepare: exactly one attempt", [e["phase"] for e in replaces(ev)] == [PREPARE] and s.state()["error"] == "rejected: over_budget")
    ev = s.step(lambda: s.js("slide.start()"))
    check("rejected prepare: no retry loop", replaces(ev) == [])
    s.js("a.x = 20")
    s.cmd("policy prepare ok")
    ev = s.step(lambda: s.js("a.glassRegion.hasInk = false"))
    check("a different card list gets one new attempt", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE] and s.state()["error"] == "")
    s.cmd("policy activate reject")
    ev = s.step(lambda: s.js("a.x = 22"))
    r = replaces(ev)
    check("rejected update: fallback, then clear", [e["phase"] for e in r] == [ACTIVATE, CLEAR]
          and commit_after(ev, ev.index(r[1]))["pixel"] == "ffff0000" and s.state()["status"] == "fallback")
    s.cmd("policy activate ok")
    ev = s.step(lambda: s.js("a.x = 20; many.active = true"))
    check("more than 64 cards: fallback, no request", replaces(ev) == [] and s.state()["count"] == 72 and "64" in s.state()["error"])
    ev = s.step(lambda: s.js("many.active = false"))
    check("back under the limit: handshake", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE])
    finish(s)


def test_lifetime(loop):
    s = activated(loop)
    ev = s.step(lambda: s.js("root.shown = false"))
    kinds = [e["ev"] for e in ev]
    i = ev.index(replaces(ev)[0]) if replaces(ev) else 0
    check("window hidden: clear, then unmap", [e["phase"] for e in replaces(ev)] == [CLEAR] and commit_after(ev, i)["kind"] != "none", commit_after(ev, i))
    check("glass handle destroyed before its wl_surface", "glass_destroy" in kinds
          and all(not e["glass_alive"] for e in ev if e["ev"] == "surface_destroy"))
    ev = s.step(lambda: s.js("root.shown = true"))
    check("window shown: new binding, handshake", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE]
          and any(e["ev"] == "get_surface" for e in ev) and s.state()["active"])
    for _ in range(25):
        s.js("root.shown = !root.shown; a.x = 20 + Math.random() * 10")
    s.js("root.shown = true; a.x = 20")
    s.settle()
    check("25 rapid hide/show cycles", s.alive() and s.state()["active"])
    ev = s.step(lambda: s.cmd("global off"))
    st = s.state()
    check("global removed: unavailable, plate back", not st["available"] and not st["active"] and st["status"] == "unavailable"
          and replaces(ev) == [] and [e for e in ev if e["ev"] == "commit"][0]["pixel"] == "ffff0000")
    ev = s.step(lambda: s.cmd("global on"))
    check("global back: handshake", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE] and s.state()["active"])
    s.cmd("policy prepare silent")
    ev = s.step(lambda: s.js("glass.enabled = false; glass.enabled = true"))
    s.js("glass.clear()")
    s.settle()
    s.js("glass.syncNow()")
    s.settle()
    ev = s.step(lambda: s.js("slide.start()"))
    check("no answer to prepare: waits, sends nothing more", replaces(ev) == [] and s.state()["status"] == "preparing")
    quiet, woke = rest(s)
    check("no answer to prepare: idle for 3 s", quiet == [] and woke == {}, woke)
    finish(s)


def test_popup(loop):
    s = activated(loop)
    ev = s.step(lambda: s.js("popup.visible = true"))
    r = replaces(ev)
    check("popup: own surface, own handshake", [e["phase"] for e in r] == [PREPARE, ACTIVATE] and len({e["s"] for e in r}) == 1
          and r[0]["s"] != replaces(s.events)[0]["s"] and decode(r[1])[0][1:6] == (2048, 2048, 84 * 256, 44 * 256, 12 * 256), r and decode(r[-1]))
    ev = s.step(lambda: s.js("popup.visible = false"))
    check("popup closed: clear, parent untouched", {(e["phase"], e["s"]) for e in replaces(ev)} == {(CLEAR, r[0]["s"])} and s.state()["active"])
    finish(s)


def test_reload(loop):
    s = activated(loop)
    shell = s.config / "shell.qml"
    ev = s.step(lambda: (shell.write_text(shell.read_text() + "\n// touched\n"), time.sleep(1)))
    # Quickshell keeps the window across a reload, so ownership carries over.
    r, last = replaces(ev), [e for e in ev if e["ev"] == "commit"][-1]
    st = s.state()
    check("quickshell hot reload: new cards, no handshake, no plate", s.log().count("Configuration Loaded") == 2 and st["active"]
          and [e["phase"] for e in r] == [ACTIVATE] and [c[0] for c in decode(r[0])] == st["ids"] and last["pixel"] == "00000000",
          [e["phase"] for e in r])
    finish(s)


def test_scale(loop):
    s = activated(loop, QT_SCALE_FACTOR="2")
    r = replaces(s.events)
    check("QT_SCALE_FACTOR=2: surface-local units", (r[-1]["w"], r[-1]["h"]) == (800, 600) and decode(r[-1])[0][1:6] == (10240, 10240, 102400, 51200, 12288), decode(r[-1])[0])
    finish(s)


def test_unavailable():
    print("compositor without the protocol")
    s = Session("bridge", glass=False)
    s.wait(lambda: any(e["ev"] == "commit" and e["kind"] == "buffer" for e in s.events), "first frame")
    s.settle()
    st = s.state()
    check("unavailable", not st["available"] and not st["active"] and st["status"] == "unavailable" and st["error"] == "", st)
    ev = s.step(lambda: s.js("slide.start(); glass.syncNow(); glass.registerCard(loose, 5, 1, true, true); glass.clear()"))
    check("the Qt plate keeps painting", {e["pixel"] for e in ev if e["ev"] == "commit"} == {"ffff0000"})
    quiet, woke = rest(s)
    check("0 frames and 0 wakeups in 3 s", quiet == [] and woke == {}, woke)
    check("0 warnings, still running", s.warnings() == [] and s.alive(), s.warnings()[:3])
    ev = s.step(lambda: (s.cmd("global on"), s.js("glass.syncNow()")))
    check("protocol appears later: handshake", [e["phase"] for e in replaces(ev)] == [PREPARE, ACTIVATE])
    s.close()


def test_baseline():
    print("baseline: same window without the plugin")
    s = Session("plain")
    s.wait(lambda: any(e["ev"] == "commit" and e["kind"] == "buffer" for e in s.events), "first frame")
    s.settle()
    quiet, woke = rest(s)
    print(f"  requests={len(quiet)} wakeups={woke}")
    s.close()


LOOPS = ("threaded", "basic")
CASES = {"imports": test_imports, "baseline": test_baseline, "unavailable": test_unavailable} | {
    f"{fn.__name__[5:]}-{loop}": (lambda fn=fn, loop=loop: fn(loop)) for loop in LOOPS
    for fn in (test_handshake, test_updates, test_membership, test_clear, test_refusal, test_lifetime,
               test_popup, test_reload, test_scale)}

if __name__ == "__main__":
    if len(sys.argv) == 2:
        CASES[sys.argv[1]]()
        sys.exit(failures != 0)
    # Every case has its own compositor, runtime directory and quickshell, and
    # mostly sleeps, so a few more cases than cores is fine.
    def run(name):
        r = subprocess.run([sys.executable, __file__, name], capture_output=True, text=True, timeout=90)
        print(f"== {name}: {'ok' if r.returncode == 0 else 'FAILED'}\n{r.stdout}{r.stderr}", flush=True)
        return r.returncode == 0
    with ThreadPoolExecutor(min(6, (os.cpu_count() or 1) + 1)) as pool:
        good = list(pool.map(run, sys.argv[1:] or CASES))
    print(f"{sum(good)}/{len(good)} cases passed")
    sys.exit(not all(good))
