#!/usr/bin/python3 -IBS
# Full-stack desktop optimization scorecard (non-intrusive, read-only).
# Measures live process memory/CPU/ctx-switches, lumen-glass 5s idle deltas,
# binary sizes, CLI round-trip latencies, and measure_power.sh power/GPU/battery.
# Uses only the Python standard library (-IBS).

import argparse
import datetime
import json
import os
from pathlib import Path
import socket
import statistics
import subprocess
import sys
import time

PROC = Path("/proc")
HOME = Path.home()
BENCH_DIR = Path(__file__).resolve().parent
CLK_TCK = os.sysconf(os.sysconf_names["SC_CLK_TCK"])

BUILD_PROCS = {
    "cc1", "cc1plus", "gcc", "g++", "clang", "clang++", "rustc", "cargo",
    "ld", "ld.lld", "lld", "mold", "cmake", "ninja", "make", "go", "javac",
}


def read_text(path):
    try:
        return Path(path).read_text(errors="replace").strip()
    except OSError:
        return None


def parse_int(val):
    try:
        return int(val)
    except (TypeError, ValueError):
        return None


def read_env_map(pid):
    try:
        raw = (PROC / str(pid) / "environ").read_bytes()
    except OSError:
        return {}
    out = {}
    for item in raw.split(b"\0"):
        if b"=" in item:
            k, v = item.split(b"=", 1)
            out[k.decode("utf-8", "replace")] = v.decode("utf-8", "replace")
    return out


def read_cmdline(pid):
    try:
        raw = (PROC / str(pid) / "cmdline").read_bytes()
    except OSError:
        return []
    return [part.decode("utf-8", "replace") for part in raw.split(b"\0") if part]


def primary_hyprland_pid():
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    sig = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
    if runtime and sig and "/" not in sig:
        lock = read_text(Path(runtime) / "hypr" / sig / "hyprland.lock")
        if lock:
            pid = parse_int(lock.splitlines()[0])
            if pid and read_text(PROC / str(pid) / "comm") == "Hyprland":
                return pid
    return None


def find_session_pids():
    """Locate primary live session PIDs without touching nested test instances."""
    sig = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE", "")
    wl = os.environ.get("WAYLAND_DISPLAY", "")
    dbus = os.environ.get("DBUS_SESSION_BUS_ADDRESS", "")
    uid = os.getuid()

    candidates = {name: [] for name in ("Hyprland", "os-shell", "hanul-ime", "os-agentd")}
    hypr_primary = primary_hyprland_pid()

    for proc in PROC.iterdir():
        if not proc.name.isdigit():
            continue
        pid = int(proc.name)
        try:
            if proc.stat().st_uid != uid:
                continue
        except OSError:
            continue
        comm = read_text(proc / "comm")
        if not comm:
            continue
        cmdline = read_cmdline(pid)
        joined = " ".join(cmdline)

        target = None
        if comm == "Hyprland":
            if hypr_primary and pid != hypr_primary:
                continue
            if not hypr_primary and "/tmp/" in joined:
                continue
            target = "Hyprland"
        elif comm == "os-shell":
            target = "os-shell"
        elif comm == "hanul-ime":
            target = "hanul-ime"
        elif any(os.path.basename(arg) == "os-agentd" for arg in cmdline):
            target = "os-agentd"
        else:
            continue

        env = read_env_map(pid)
        score = 0
        if sig and env.get("HYPRLAND_INSTANCE_SIGNATURE") == sig:
            score += 4
        if wl and env.get("WAYLAND_DISPLAY") == wl:
            score += 2
        if dbus and env.get("DBUS_SESSION_BUS_ADDRESS") == dbus:
            score += 1
        if "/tmp/" in joined or "/tmp/" in env.get("XDG_RUNTIME_DIR", ""):
            score -= 10
        candidates[target].append((score, -pid, pid, joined))

    result = {}
    for name, items in candidates.items():
        if items:
            items.sort(reverse=True)
            result[name] = {"pid": items[0][2], "cmdline": items[0][3]}
        else:
            result[name] = None
    return result


def sample_proc(pid):
    stat_raw = read_text(PROC / str(pid) / "stat")
    status_raw = read_text(PROC / str(pid) / "status")
    smaps_raw = read_text(PROC / str(pid) / "smaps_rollup")
    if not stat_raw or not status_raw:
        return None
    fields = stat_raw.rsplit(") ", 1)[-1].split()
    if len(fields) < 13:
        return None
    utime = int(fields[11])
    stime = int(fields[12])
    vol = nonvol = None
    for line in status_raw.splitlines():
        if line.startswith("voluntary_ctxt_switches:"):
            vol = parse_int(line.split(":", 1)[1].strip())
        elif line.startswith("nonvoluntary_ctxt_switches:"):
            nonvol = parse_int(line.split(":", 1)[1].strip())
    rss = pss = priv_dirty = None
    if smaps_raw:
        for line in smaps_raw.splitlines():
            if ":" not in line:
                continue
            k, v = line.split(":", 1)
            parts = v.strip().split()
            if not parts:
                continue
            if k == "Rss":
                rss = parse_int(parts[0])
            elif k == "Pss":
                pss = parse_int(parts[0])
            elif k == "Private_Dirty":
                priv_dirty = parse_int(parts[0])
    return {
        "pid": pid,
        "cpu_ticks": utime + stime,
        "utime": utime,
        "stime": stime,
        "voluntary_ctxt_switches": vol,
        "nonvoluntary_ctxt_switches": nonvol,
        "rss_kb": rss,
        "pss_kb": pss,
        "private_dirty_kb": priv_dirty,
    }


def detect_background_load():
    load1, load5, load15 = os.getloadavg()
    active_builds = []
    nested_compositors = 0
    for proc in PROC.iterdir():
        if not proc.name.isdigit():
            continue
        comm = read_text(proc / "comm")
        if not comm:
            continue
        if comm in BUILD_PROCS:
            active_builds.append(comm)
        elif comm == "Hyprland":
            cmd = " ".join(read_cmdline(int(proc.name)))
            if "/tmp/" in cmd:
                nested_compositors += 1
    return {
        "loadavg_1m": round(load1, 2),
        "loadavg_5m": round(load5, 2),
        "loadavg_15m": round(load15, 2),
        "active_build_procs": len(active_builds),
        "active_build_names": sorted(set(active_builds)),
        "nested_compositors": nested_compositors,
        "noisy": len(active_builds) > 0 or nested_compositors > 0 or load1 > 1.5,
    }


def hypr_socket_send(message, timeout=3.0):
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    sig = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
    if runtime and sig:
        sock_path = os.path.join(runtime, "hypr", sig, ".socket.sock")
        if os.path.exists(sock_path):
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
                s.settimeout(timeout)
                s.connect(sock_path)
                s.sendall(message.encode("utf-8"))
                chunks = []
                while True:
                    chunk = s.recv(65536)
                    if not chunk:
                        break
                    chunks.append(chunk)
            return b"".join(chunks).decode("utf-8", "replace")
    return None


def read_lumen_stats():
    lua = (
        "local t = {} "
        "for k, v in pairs(hl.plugin.lumen_glass.stats()) do "
        "t[#t+1] = k .. \"=\" .. tostring(v) "
        "end "
        "return table.concat(t, \"\\n\")"
    )
    raw = None
    try:
        raw = hypr_socket_send("/repl " + lua)
    except OSError:
        raw = None
    if raw is None:
        try:
            done = subprocess.run(
                ["hyprctl", "repl", lua],
                capture_output=True, text=True, timeout=3, check=False,
            )
            if done.returncode == 0:
                raw = done.stdout
        except OSError:
            return None
    if not raw or "unknown request" in raw or "error:" in raw.lower():
        return None
    # Strip optional Lua/JSON quoting if hyprctl quoted it
    text = raw.strip()
    if len(text) >= 2 and text[0] == "\"" and text[-1] == "\"":
        text = text[1:-1].replace("\\n", "\n")
    parsed = {}
    for line in text.splitlines():
        if "=" not in line:
            continue
        k, v = line.split("=", 1)
        k, v = k.strip(), v.strip()
        if v in ("true", "false"):
            parsed[k] = (v == "true")
        else:
            iv = parse_int(v)
            parsed[k] = iv if iv is not None else v
    return parsed or None


def measure_binaries(os_ctl_path):
    targets = [
        ("os-shell", HOME / ".local/bin/os-shell"),
        ("os-shell-ctl", HOME / ".local/bin/os-shell-ctl"),
        ("os-settings", HOME / ".local/bin/os-settings"),
        ("os-lock", HOME / ".local/bin/os-lock"),
        ("uiui-kitgallery", HOME / ".local/bin/uiui-kitgallery"),
        ("os-ctl", Path(os_ctl_path)),
        ("os-bridge-mcp", HOME / ".local/bin/os-bridge-mcp"),
        ("lumen-glass.so", HOME / ".local/lib/lumen-glass.so"),
    ]
    out = {}
    for name, path in targets:
        try:
            size = path.stat().st_size
            out[name] = {"path": str(path), "bytes": size, "kib": round(size / 1024, 1), "mib": round(size / (1024 * 1024), 3)}
        except OSError:
            out[name] = {"path": str(path), "bytes": None, "kib": None, "mib": None}
    return out


def measure_cli(argv, runs=10, timeout=10.0):
    samples_ms = []
    ok = True
    error = None
    for _ in range(runs):
        t0 = time.perf_counter()
        try:
            done = subprocess.run(
                argv,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
                timeout=timeout,
                text=True,
            )
            dt = (time.perf_counter() - t0) * 1000.0
            if done.returncode != 0:
                ok = False
                error = (done.stderr.strip() or f"exit {done.returncode}").splitlines()[-1]
                break
            samples_ms.append(round(dt, 3))
        except (OSError, subprocess.TimeoutExpired) as e:
            ok = False
            error = str(e)
            break
    if not ok or not samples_ms:
        return {"argv": argv, "ok": False, "error": error, "runs": len(samples_ms), "median_ms": None, "min_ms": None, "max_ms": None, "samples_ms": samples_ms}
    return {
        "argv": argv,
        "ok": True,
        "runs": len(samples_ms),
        "median_ms": round(statistics.median(samples_ms), 2),
        "min_ms": round(min(samples_ms), 2),
        "max_ms": round(max(samples_ms), 2),
        "p90_ms": round(sorted(samples_ms)[max(0, int(len(samples_ms) * 0.9) - 1)], 2),
        "samples_ms": samples_ms,
    }


def run_measure_power(seconds):
    script = BENCH_DIR / "measure_power.sh"
    if not script.exists():
        return {"ok": False, "error": f"{script} not found"}
    try:
        done = subprocess.run(
            [str(script), str(seconds), "--json"],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=seconds + 15,
        )
    except (OSError, subprocess.TimeoutExpired) as e:
        return {"ok": False, "error": str(e)}
    if done.returncode != 0:
        return {"ok": False, "error": done.stderr.strip() or f"exit {done.returncode}"}
    try:
        raw = json.loads(done.stdout)
    except ValueError as e:
        return {"ok": False, "error": f"invalid JSON from measure_power.sh: {e}"}

    samples = raw.get("samples") or []
    mains = samples[0].get("mains", {}) if samples else {}
    ac_online = any(v == 1 for v in mains.values())
    batteries = {}
    for name, b in (raw.get("batteries") or {}).items():
        status_list = b.get("status") or []
        raw_w = b.get("raw_W") or {}
        batteries[name] = {
            "status": "/".join(status_list) if status_list else "unknown",
            "ac_online": ac_online,
            "raw_source": b.get("raw_source"),
            "raw_W_mean": round(raw_w["mean"], 3) if raw_w.get("mean") is not None else None,
            "raw_W_min": round(raw_w["min"], 3) if raw_w.get("min") is not None else None,
            "raw_W_max": round(raw_w["max"], 3) if raw_w.get("max") is not None else None,
            "accepted_raw_W": round(b["accepted_raw_W"], 3) if b.get("accepted_raw_W") is not None else None,
            "discharge_W": round(b["discharge_W"], 3) if b.get("discharge_W") is not None else None,
            "flags": b.get("flags") or [],
        }

    def stat_round(d, digits=1):
        if not d:
            return None
        return {k: round(d[k], digits) if k != "n" and d.get(k) is not None else d.get(k) for k in ("mean", "min", "max", "n")}

    hypr_drm = (raw.get("drm") or {}).get("Hyprland") or {}
    return {
        "ok": True,
        "elapsed_s": round(raw.get("elapsed_s", seconds), 3),
        "card": raw.get("card"),
        "pci": raw.get("pci"),
        "mains": mains,
        "ac_online": ac_online,
        "cpu_busy_percent": round(raw["cpu_busy_percent"], 2) if raw.get("cpu_busy_percent") is not None else None,
        "cpu_MHz": stat_round(raw.get("cpu_MHz"), 1),
        "gt_c6_percent": round(raw["gt_c6_percent"], 2) if raw.get("gt_c6_percent") is not None else None,
        "gpu_act_MHz": stat_round(raw.get("gpu_act_MHz"), 1),
        "gpu_req_MHz": stat_round(raw.get("gpu_req_MHz"), 1),
        "hyprland_rcs_percent": round(hypr_drm["rcs_percent"], 4) if hypr_drm.get("rcs_percent") is not None else None,
        "hyprland_delta_cycles": hypr_drm.get("delta_cycles"),
        "batteries": batteries,
        "flags": raw.get("flags") or [],
    }


def collect(args):
    ts = datetime.datetime.now().astimezone().isoformat(timespec="seconds")
    load_before = detect_background_load()
    pids = find_session_pids()

    # Start of 5s idle window
    t0 = time.monotonic()
    procs_a = {name: sample_proc(info["pid"]) if info else None for name, info in pids.items()}
    lumen_a = read_lumen_stats()

    # Run measure_power.sh over the exact same window
    power = run_measure_power(args.duration)

    # End of 5s idle window
    lumen_b = read_lumen_stats()
    procs_b = {name: sample_proc(info["pid"]) if info else None for name, info in pids.items()}
    elapsed = time.monotonic() - t0
    load_after = detect_background_load()

    # Summarize processes
    processes = {}
    for name in ("os-shell", "hanul-ime", "os-agentd", "Hyprland"):
        a, b = procs_a.get(name), procs_b.get(name)
        if not a or not b:
            processes[name] = {"running": False, "pid": pids[name]["pid"] if pids.get(name) else None}
            continue
        dticks = b["cpu_ticks"] - a["cpu_ticks"]
        dvol = (b["voluntary_ctxt_switches"] - a["voluntary_ctxt_switches"]) if None not in (a["voluntary_ctxt_switches"], b["voluntary_ctxt_switches"]) else None
        dnonvol = (b["nonvoluntary_ctxt_switches"] - a["nonvoluntary_ctxt_switches"]) if None not in (a["nonvoluntary_ctxt_switches"], b["nonvoluntary_ctxt_switches"]) else None
        cpu_pct = round(100.0 * dticks / (CLK_TCK * elapsed), 2) if elapsed > 0 else None
        processes[name] = {
            "running": True,
            "pid": b["pid"],
            "rss_kb": b["rss_kb"],
            "pss_kb": b["pss_kb"],
            "private_dirty_kb": b["private_dirty_kb"],
            "rss_mib": round(b["rss_kb"] / 1024, 2) if b["rss_kb"] is not None else None,
            "pss_mib": round(b["pss_kb"] / 1024, 2) if b["pss_kb"] is not None else None,
            "private_dirty_mib": round(b["private_dirty_kb"] / 1024, 2) if b["private_dirty_kb"] is not None else None,
            "delta_cpu_ticks": dticks,
            "cpu_percent": cpu_pct,
            "delta_voluntary_ctxt_switches": dvol,
            "delta_nonvoluntary_ctxt_switches": dnonvol,
            "elapsed_s": round(elapsed, 3),
        }

    # Summarize lumen-glass deltas
    lumen = {"available": False}
    if lumen_a and lumen_b:
        delta_keys = ("d1", "d2", "finish", "frames", "gl_errors", "cache_hits", "cache_misses", "allocations", "evictions", "wakeups", "frames_requested")
        deltas = {}
        for k in delta_keys:
            if isinstance(lumen_a.get(k), int) and isinstance(lumen_b.get(k), int):
                deltas[k] = lumen_b[k] - lumen_a[k]
        lumen = {
            "available": True,
            "elapsed_s": round(elapsed, 3),
            "delta": deltas,
            "pool_peak_bytes": lumen_b.get("pool_peak"),
            "pool_peak_mib": round(lumen_b["pool_peak"] / (1024 * 1024), 2) if isinstance(lumen_b.get("pool_peak"), int) else None,
            "pool_peak_delta_bytes": (lumen_b["pool_peak"] - lumen_a["pool_peak"]) if isinstance(lumen_a.get("pool_peak"), int) and isinstance(lumen_b.get("pool_peak"), int) else None,
            "pool_bytes_end": lumen_b.get("pool_bytes"),
            "gl_errors_total": lumen_b.get("gl_errors"),
            "active_surfaces": lumen_b.get("active_surfaces"),
            "mode": lumen_b.get("mode"),
        }

    # Binary sizes
    os_ctl_bin = args.os_ctl or str(HOME / ".local/bin/os-ctl")
    binaries = measure_binaries(os_ctl_bin)

    # CLI round-trip latencies (after idle window so they do not perturb idle stats)
    cli_targets = [
        ("os-shell-ctl ping", [str(HOME / ".local/bin/os-shell-ctl"), "ping"]),
        ("os-shell-ctl status", [str(HOME / ".local/bin/os-shell-ctl"), "status"]),
        ("os-ctl window list", [os_ctl_bin, "window", "list"]),
        ("os-ctl a11y status", [os_ctl_bin, "a11y", "status"]),
        ("os-ctl audit --lines 1", [os_ctl_bin, "audit", "--lines", "1"]),
        ("hanul-ctl status", [str(HOME / ".local/bin/hanul-ctl"), "status"]),
    ]
    cli = {label: measure_cli(argv, runs=args.runs) for label, argv in cli_targets}

    return {
        "schema_version": 1,
        "timestamp": ts,
        "duration_s": args.duration,
        "cli_runs": args.runs,
        "clk_tck": CLK_TCK,
        "system_load": {
            "before": load_before,
            "after": load_after,
            "noisy": load_before["noisy"] or load_after["noisy"],
        },
        "processes": processes,
        "lumen_glass": lumen,
        "binaries": binaries,
        "cli_latency": cli,
        "power": power,
    }


def fmt_num(val, suffix="", digits=2):
    if val is None:
        return "n/a"
    if isinstance(val, int):
        return f"{val}{suffix}"
    return f"{val:.{digits}f}{suffix}"


def fmt_size(b):
    if b is None:
        return "missing"
    if b >= 1024 * 1024:
        return f"{b / (1024 * 1024):.2f} MiB ({b:,} B)"
    return f"{b / 1024:.1f} KiB ({b:,} B)"


def fmt_delta(before, after, unit="", lower_is_better=True):
    if before is None or after is None:
        return "n/a"
    diff = after - before
    pct = f" ({(diff / before) * 100:+.1f}%)" if before != 0 else ""
    sign = "+" if diff > 0 else ""
    if isinstance(before, int) and isinstance(after, int):
        return f"{sign}{diff}{unit}{pct}"
    return f"{sign}{diff:.2f}{unit}{pct}"


def render_markdown(data, baseline=None):
    lines = []
    lines.append(f"## Full-Stack Optimization Scorecard ({data['timestamp']})")
    load_b = data["system_load"]["before"]
    load_a = data["system_load"]["after"]
    note = ""
    if data["system_load"]["noisy"]:
        builds = sorted(set(load_b["active_build_names"] + load_a["active_build_names"]))
        extra = []
        if builds:
            extra.append(f"build procs={','.join(builds)}")
        if max(load_b["nested_compositors"], load_a["nested_compositors"]) > 0:
            extra.append(f"nested Hyprland={max(load_b['nested_compositors'], load_a['nested_compositors'])}")
        note = " **WARNING: noisy host load** (" + "; ".join(extra or [f"load1={load_b['loadavg_1m']}"]) + ")"
    lines.append(f"- Window: `{data['duration_s']}s` idle | CLI runs: `{data['cli_runs']}` | Load avg (1m): `{load_b['loadavg_1m']}` -> `{load_a['loadavg_1m']}`{note}")
    lines.append("")

    # 1. Processes
    lines.append("### 1. Live Processes (RAM + 5s Idle CPU / Context Switches)")
    if baseline:
        lines.append("| Process | PID | RSS (MiB) | PSS (MiB) | Private_Dirty (MiB) | ΔPSS | 5s CPU Ticks (CPU%) | 5s Vol CtxSw |")
        lines.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    else:
        lines.append("| Process | PID | RSS (MiB) | PSS (MiB) | Private_Dirty (MiB) | 5s CPU Ticks (CPU%) | 5s Vol CtxSw |")
        lines.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
    for name in ("os-shell", "hanul-ime", "os-agentd", "Hyprland"):
        p = data["processes"].get(name) or {}
        if not p.get("running"):
            cols = [name, "not running", "-", "-", "-", "-", "-"]
            if baseline:
                cols.insert(5, "-")
            lines.append("| " + " | ".join(cols) + " |")
            continue
        cpu_str = f"{p['delta_cpu_ticks']} ({fmt_num(p['cpu_percent'], '%', 2)})"
        row = [
            f"`{name}`",
            str(p["pid"]),
            fmt_num(p["rss_mib"]),
            fmt_num(p["pss_mib"]),
            fmt_num(p["private_dirty_mib"]),
            cpu_str,
            fmt_num(p["delta_voluntary_ctxt_switches"]),
        ]
        if baseline:
            bp = (baseline.get("processes") or {}).get(name) or {}
            row.insert(5, fmt_delta(bp.get("pss_mib"), p.get("pss_mib"), " MiB"))
        lines.append("| " + " | ".join(row) + " |")
    lines.append("")

    # 2. lumen-glass
    lines.append("### 2. `lumen-glass` 5s Idle Delta")
    lg = data["lumen_glass"]
    if lg.get("available"):
        d = lg["delta"]
        lines.append("| Metric | 5s Idle Delta / Value |")
        lines.append("| --- | ---: |")
        for k in ("d1", "d2", "finish", "frames", "gl_errors"):
            lines.append(f"| `{k}` | {fmt_num(d.get(k))} |")
        peak_str = f"{fmt_num(lg.get('pool_peak_mib'))} MiB ({fmt_num(lg.get('pool_peak_bytes'))} B, Δ={fmt_num(lg.get('pool_peak_delta_bytes'))} B)"
        lines.append(f"| `pool_peak` | {peak_str} |")
        lines.append(f"| `pool_bytes` (end) | {fmt_num(lg.get('pool_bytes_end'))} B |")
    else:
        lines.append("_lumen-glass stats unavailable_")
    lines.append("")

    # 3. Binary Sizes
    lines.append("### 3. Binary Sizes")
    if baseline:
        lines.append("| Binary | Size | Δ Size |")
        lines.append("| --- | ---: | ---: |")
    else:
        lines.append("| Binary | Size |")
        lines.append("| --- | ---: |")
    for name, info in data["binaries"].items():
        if baseline:
            bb = (baseline.get("binaries") or {}).get(name) or {}
            delta_s = fmt_delta(bb.get("bytes"), info.get("bytes"), " B")
            lines.append(f"| `{name}` | {fmt_size(info.get('bytes'))} | {delta_s} |")
        else:
            lines.append(f"| `{name}` | {fmt_size(info.get('bytes'))} |")
    lines.append("")

    # 4. CLI Latencies
    lines.append(f"### 4. CLI Round-Trip Latency (Median of {data['cli_runs']} runs)")
    if baseline:
        lines.append("| Command | Median (ms) | Min..Max (ms) | Δ Median |")
        lines.append("| --- | ---: | ---: | ---: |")
    else:
        lines.append("| Command | Median (ms) | Min..Max (ms) |")
        lines.append("| --- | ---: | ---: |")
    for label, info in data["cli_latency"].items():
        if not info.get("ok"):
            val = f"ERR: {info.get('error')}"
            span = "-"
        else:
            val = fmt_num(info["median_ms"], " ms", 2)
            span = f"{fmt_num(info['min_ms'], '', 2)}..{fmt_num(info['max_ms'], '', 2)}"
        if baseline:
            bc = (baseline.get("cli_latency") or {}).get(label) or {}
            delta_c = fmt_delta(bc.get("median_ms"), info.get("median_ms"), " ms")
            lines.append(f"| `{label}` | {val} | {span} | {delta_c} |")
        else:
            lines.append(f"| `{label}` | {val} | {span} |")
    lines.append("")

    # 5. Power / GPU / Battery
    lines.append("### 5. Power / GPU Frequency / Battery (`measure_power.sh`)")
    pw = data["power"]
    if not pw.get("ok"):
        lines.append(f"_measure_power.sh error: {pw.get('error')}_")
    else:
        lines.append("| Metric | Value |")
        lines.append("| --- | ---: |")
        lines.append(f"| CPU busy / mean MHz | {fmt_num(pw.get('cpu_busy_percent'), '%', 2)} / {fmt_num((pw.get('cpu_MHz') or {}).get('mean'), ' MHz', 1)} |")
        g_act = pw.get("gpu_act_MHz") or {}
        g_req = pw.get("gpu_req_MHz") or {}
        lines.append(f"| GT0 C6 residency | {fmt_num(pw.get('gt_c6_percent'), '%', 2)} |")
        lines.append(f"| GPU freq actual / requested | {fmt_num(g_act.get('mean'), ' MHz', 1)} [{fmt_num(g_act.get('min'), '', 0)}..{fmt_num(g_act.get('max'), '', 0)}] / {fmt_num(g_req.get('mean'), ' MHz', 1)} |")
        lines.append(f"| Hyprland DRM RCS% | {fmt_num(pw.get('hyprland_rcs_percent'), '%', 4)} (cycles={fmt_num(pw.get('hyprland_delta_cycles'))}) |")
        mains_str = "AC online" if pw.get("ac_online") else "On battery"
        lines.append(f"| Power state | {mains_str} ({pw.get('mains') or {}}) |")
        if not pw.get("batteries"):
            lines.append("| Battery | unavailable |")
        else:
            for bname, b in pw["batteries"].items():
                if b["ac_online"] or b["status"] != "Discharging":
                    val = f"{b['status']} (AC/non-discharging; raw flow {fmt_num(b['raw_W_mean'], ' W', 3)})"
                else:
                    val = f"{b['status']} | raw {fmt_num(b['raw_W_mean'], ' W', 3)} [{fmt_num(b['raw_W_min'], '', 3)}..{fmt_num(b['raw_W_max'], '', 3)}] (accepted {fmt_num(b['accepted_raw_W'], ' W', 3)})"
                lines.append(f"| `{bname}` | {val} |")
    return "\n".join(lines)


def main():
    p = argparse.ArgumentParser(prog="scorecard.sh", description="Full-stack desktop optimization scorecard.")
    p.add_argument("-d", "--duration", type=float, default=5.0, help="idle sampling window in seconds (default 5)")
    p.add_argument("-n", "--runs", type=int, default=10, help="CLI latency runs per command (default 10)")
    p.add_argument("--os-ctl", help="override path to os-ctl binary for CLI latency & size measurement")
    p.add_argument("--json", action="store_true", help="print JSON only to stdout")
    p.add_argument("--out", metavar="JSON_PATH", help="write full JSON report to this path (still prints Markdown unless --json)")
    p.add_argument("--compare", metavar="BASELINE_JSON", help="compare current run against a saved baseline JSON")
    args = p.parse_args()

    baseline = None
    if args.compare:
        baseline = json.loads(Path(args.compare).read_text(encoding="utf-8"))

    data = collect(args)
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    if args.json:
        print(json.dumps(data, indent=2, ensure_ascii=False))
    else:
        print(render_markdown(data, baseline=baseline))


if __name__ == "__main__":
    main()
