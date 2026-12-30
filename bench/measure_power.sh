#!/bin/sh
# Passive xe / battery sampler. No temporary files, privilege changes, or control writes.
# Keep stdin available for --frames -. Isolated Python uses only the standard library.
exec python3 -IBS -c '
import argparse
import csv
import datetime
import json
import math
import os
from pathlib import Path
import statistics
import sys
import time

PROC = Path("/proc")
SYS = Path("/sys/class")
NAMES = {"Hyprland": "Hyprland", "quickshell": "Quickshell", "qs": "Quickshell"}
MAX_W = 150  # Sanity check for this 15 W class laptop, not a generic battery spec.


def read(path):
    try:
        return path.read_text(errors="replace").strip()
    except OSError:
        return None


def number(value):
    try:
        return int(value)
    except (ValueError, TypeError):
        return None


def num(path):
    return number(read(path))


def describe(items):
    values = [v for v in items if v is not None]
    if not values:
        return None
    return dict(mean=statistics.fmean(values), min=min(values), max=max(values), n=len(values))


def pretty(value, digits=3):
    return "n/a" if value is None else f"{value:.{digits}f}"


def unit(value, suffix, digits=3):
    return "n/a" if value is None else pretty(value, digits) + suffix


def span(stats, digits=1):
    if not stats:
        return "n/a"
    return "{} [{}..{}]".format(*(pretty(stats[k], digits) for k in ("mean", "min", "max")))


def pick_device(name):
    cards = sorted((SYS / "drm").glob("card[0-9]*"))
    for card in cards:
        if not card.name[4:].isdigit() or (name and card.name != name):
            continue
        device = card / "device"
        if (device / "driver").resolve().name == "xe":
            return card.name, device.resolve().name, device / "tile0/gt0"
    if name:
        raise ValueError("No xe device for " + name)
    return None, None, None


def power_supplies():
    # Avoid unrelated Bluetooth/USB peripheral batteries. All values retain sysfs units.
    packs = {}
    for bat in sorted((SYS / "power_supply").glob("BAT*")):
        if num(bat / "present") == 0:
            continue
        packs[bat.name] = dict(status=read(bat / "status"),
                               power_uW=num(bat / "power_now"),
                               energy_uWh=num(bat / "energy_now"),
                               voltage_uV=num(bat / "voltage_now"),
                               current_uA=num(bat / "current_now"))
    return packs


def power_summary(records, seconds, suspended):
    result = {}
    plugged_in = any(1 in r["mains"].values() for r in records)
    for name in sorted({name for r in records for name in r["packs"]}):
        samples = [r["packs"].get(name, {}) for r in records]
        status = sorted({s.get("status") or "missing" for s in samples})
        raw = [s.get("power_uW") for s in samples]
        energy = [s.get("energy_uWh") for s in samples]
        powers = [v / 1e6 for v in raw if v is not None]
        source = "power_now"
        if not powers:
            powers = [abs(s["current_uA"]) * s["voltage_uV"] / 1e12 for s in samples
                      if s.get("current_uA") is not None and s.get("voltage_uV") is not None]
            source = "abs(current_now) x voltage_now"
        flags = []
        on_battery = status == ["Discharging"] and not suspended and not plugged_in
        if status != ["Discharging"]:
            flags.append("battery flow only, no continuous discharge")
        elif plugged_in:
            flags.append("external power was online, discard discharge estimate")
        plausible = len(powers) == len(samples) and all(0 < p <= MAX_W for p in powers)
        if not plausible:
            flags.append("raw missing, zero or implausible (>150 W or negative)")
        slope = None
        if on_battery and None not in energy:
            if all(x >= y for x, y in zip(energy, energy[1:])) and energy[0] > energy[-1]:
                estimate = (energy[0] - energy[-1]) * 0.0036 / seconds
                if 0 < estimate <= MAX_W:
                    slope = estimate
                else:
                    flags.append("implausible energy drop")
            else:
                flags.append("energy flat or increased")
        elif on_battery:
            flags.append("energy_now unavailable")
        if seconds < 60 and slope is not None:
            flags.append("short window, energy estimate is provisional")
        mean_raw = statistics.fmean(powers) if plausible and on_battery else None
        if (mean_raw is not None and slope is not None and seconds >= 60
                and abs(mean_raw - slope) > max(1, 0.25 * slope)):
            flags.append("raw disagrees with energy estimate")
            mean_raw = None
        result[name] = dict(status=status, raw_source=source, raw_W=describe(powers),
                            accepted_raw_W=mean_raw, energy_start_uWh=energy[0],
                            energy_end_uWh=energy[-1], discharge_W=slope, flags=flags)
    return result


def session_pid():
    runtime, sig = os.getenv("XDG_RUNTIME_DIR"), os.getenv("HYPRLAND_INSTANCE_SIGNATURE")
    if not runtime or not sig or "/" in sig:
        return None
    lock = read(Path(runtime) / "hypr" / sig / "hyprland.lock")
    pid = number(lock.splitlines()[0]) if lock else None
    return pid if pid and read(PROC / str(pid) / "comm") == "Hyprland" else None


def drm_snapshot(pci, pids, primary):
    """Only read DRM fdinfo at endpoints. A read can wake the GT."""
    groups = {k: dict(processes=[], fds=0, clients={}, unreadable=0)
              for k in ("Hyprland", "Quickshell")}
    if not pci:
        return groups
    for proc in PROC.iterdir():
        if not proc.name.isdigit() or (pids and int(proc.name) not in pids):
            continue
        group = NAMES.get(read(proc / "comm"))
        if not group:
            continue
        info = groups[group]
        stat = (read(proc / "stat") or "").rsplit(") ", 1)[-1].split()
        if len(stat) < 20:
            info["unreadable"] += 1
            continue
        # Exclude nested test compositors and their directly spawned shells.
        if primary and group == "Hyprland" and int(proc.name) != primary:
            continue
        if (primary and group == "Quickshell" and int(stat[1]) != primary
                and read(PROC / stat[1] / "comm") == "Hyprland"):
            continue
        info["processes"].append(f"{proc.name}@{stat[19]}")  # PID and start ticks
        try:
            fds = list((proc / "fd").iterdir())
        except OSError:
            info["unreadable"] += 1
            continue
        for fd in fds:
            try:
                if not os.readlink(fd).startswith("/dev/dri/"):
                    continue
            except FileNotFoundError:
                continue
            except OSError:
                info["unreadable"] += 1
                continue
            text = read(proc / "fdinfo" / fd.name)
            if not text:
                info["unreadable"] += 1
                continue
            fields = {key: v.strip() for key, sep, v in
                      (s.partition(":") for s in text.splitlines()) if sep}
            if fields.get("drm-driver") != "xe" or fields.get("drm-pdev") != pci:
                continue
            client = number(fields.get("drm-client-id"))
            busy = number(fields.get("drm-cycles-rcs"))
            total = number(fields.get("drm-total-cycles-rcs"))
            cap = number(fields.get("drm-engine-capacity-rcs", 1))
            if None in (client, busy, total, cap) or cap < 1:
                info["unreadable"] += 1
                continue
            info["fds"] += 1
            # dup() and inherited FDs report the same client accounting.
            info["clients"].setdefault(f"{pci}/{client}", (busy, total, cap))
    return groups


def drm_summary(first, last, suspended):
    result = {}
    shared = any(snapshot["Hyprland"]["clients"].keys() & snapshot["Quickshell"]["clients"].keys()
                 for snapshot in (first, last))
    for name, start in first.items():
        end = last[name]
        a, b = start["clients"], end["clients"]
        flags = []
        if not a or not b:
            flags.append("no matching xe clients at one or both endpoints")
        if sorted(start["processes"]) != sorted(end["processes"]) or a.keys() != b.keys():
            flags.append("process/client set changed")
        if start["unreadable"] or end["unreadable"]:
            flags.append("incomplete fdinfo")
        if shared:
            flags.append("client shared between targets, attribution ambiguous")
        if suspended:
            flags.append("suspend detected")
        deltas = {}
        for key in sorted(a.keys() & b.keys()):
            used, total, cap = b[key][0] - a[key][0], b[key][1] - a[key][1], b[key][2]
            if used < 0 or total <= 0 or cap != a[key][2] or used > cap * total:
                flags.append("bad/reset counter " + key)
                continue
            deltas[key] = dict(cycles=used, total=total, capacity=cap,
                               percent=100 * used / (total * cap))
        # The total counter is a common time base. Never add it across clients.
        pct = sum(d["percent"] for d in deltas.values())
        if pct > 100:
            flags.append("aggregate exceeds RCS capacity")
        result[name] = dict(pids=sorted(int(p.split("@")[0]) for p in start["processes"]),
                            fds=start["fds"], clients=len(a), per_client=deltas,
                            delta_cycles=None if flags else sum(d["cycles"] for d in deltas.values()),
                            rcs_percent=None if flags else pct, flags=flags)
    return result


def read_sensors(gt, cpufiles):
    before = time.monotonic()
    packs = power_supplies()
    mains = {p.name: num(p / "online") for p in (SYS / "power_supply").glob("*")
             if read(p / "type") == "Mains"}
    after = time.monotonic()
    freq = [num(f) for f in cpufiles]
    cpu = (read(PROC / "stat") or "").splitlines()
    ticks = list(map(int, cpu[0].split()[1:9])) if cpu else []
    return dict(mono_s=(before + after) / 2, packs=packs, mains=mains, cpu_ticks=ticks,
                cpu_kHz=freq, act_MHz=num(gt / "freq0/act_freq") if gt else None,
                req_MHz=num(gt / "freq0/cur_freq") if gt else None,
                idle_ms=num(gt / "gtidle/idle_residency_ms") if gt else None,
                brightness={f.parent.name: num(f) for f in
                            (SYS / "backlight").glob("*/actual_brightness")})


def measure(args):
    card, pci, gt = pick_device(args.card)
    cpufiles = sorted(Path("/sys/devices/system/cpu").glob("cpu[0-9]*/cpufreq/scaling_cur_freq"))
    start = datetime.datetime.now().astimezone().isoformat(timespec="seconds")
    primary = None if args.pid else session_pid()
    drm_a = drm_snapshot(pci, args.pid, primary)
    boot = time.clock_gettime(time.CLOCK_BOOTTIME)
    samples = [read_sensors(gt, cpufiles)]
    t0 = samples[0]["mono_s"]
    stop = t0 + args.seconds
    deadline = min(t0 + args.interval, stop)
    while True:
        time.sleep(max(0, deadline - time.monotonic()))
        samples.append(read_sensors(gt, cpufiles))
        if deadline == stop or samples[-1]["mono_s"] >= stop:
            break
        deadline = min(stop, deadline + args.interval)
        if deadline < time.monotonic():
            deadline = min(stop, time.monotonic() + args.interval)
    t = samples[-1]["mono_s"] - t0
    suspended = time.clock_gettime(time.CLOCK_BOOTTIME) - boot - t > 0.25
    drm_b = drm_snapshot(pci, args.pid, primary)
    first, last = samples[0], samples[-1]
    ticks = [b - a for a, b in zip(first["cpu_ticks"], last["cpu_ticks"])]
    busy = c6 = None
    flags = []
    if len(ticks) >= 5 and min(ticks) >= 0 and sum(ticks) > 0:
        busy = 100 * (1 - (ticks[3] + ticks[4]) / sum(ticks))
    if None not in (first["idle_ms"], last["idle_ms"]):
        ratio = (last["idle_ms"] - first["idle_ms"]) / (10 * t)
        if 0 <= ratio <= 100.1 and not suspended:
            c6 = min(100, ratio)
        else:
            flags.append("invalid GT idle interval")
    if suspended:
        flags.append("suspend detected, discard run")
    if any(row["brightness"] != first["brightness"] for row in samples):
        flags.append("panel brightness changed")
    if any(row["mains"] != first["mains"] for row in samples):
        flags.append("mains changed, discard run")
    result = dict(start=start, elapsed_s=t, card=card, pci=pci, brightness=first["brightness"],
                  cpu_busy_percent=busy, gt_c6_percent=c6, flags=flags,
                  cpu_MHz=describe(k / 1000 for r in samples for k in r["cpu_kHz"] if k is not None),
                  gpu_act_MHz=describe(r["act_MHz"] for r in samples),
                  gpu_req_MHz=describe(r["req_MHz"] for r in samples),
                  batteries=power_summary(samples, t, suspended),
                  drm=drm_summary(drm_a, drm_b, suspended))
    if args.json:
        result.update(samples=samples, drm_start=drm_a, drm_end=drm_b)
        print(json.dumps(result, allow_nan=False))
        return
    print("{}  {:.3f} s  {} samples  xe {} {}".format(start, t, len(samples), card or "n/a", pci or ""))
    print("Panel brightness (raw)", first["brightness"] or "n/a", "| mains online", first["mains"] or "n/a")
    if not result["batteries"]:
        print("BAT* unavailable")
    for name, b in result["batteries"].items():
        print("{} {} | {} mean [min..max] {} W".format(
            name, "/".join(b["status"]), b["raw_source"], span(b["raw_W"], 3)))
        print("  energy_now {} -> {} uWh | discharge from energy {} | accepted raw {}".format(
            b["energy_start_uWh"], b["energy_end_uWh"], unit(b["discharge_W"], " W"),
            unit(b["accepted_raw_W"], " W")))
        for flag in b["flags"]:
            print("  !", flag)
    print("CPU busy {} | sampled MHz mean [min..max] {}".format(unit(busy, "%", 2), span(result["cpu_MHz"])))
    print("GT0 C6 {} | sampled MHz actual {} requested {}".format(
        unit(c6, "%", 2), span(result["gpu_act_MHz"]), span(result["gpu_req_MHz"])))
    for name, d in result["drm"].items():
        used = d["delta_cycles"]
        print("{} {} | {} FDs / {} unique clients | delta drm-cycles-rcs {} | RCS {}".format(
            name, d["pids"], d["fds"], d["clients"], "n/a" if used is None else used,
            unit(d["rcs_percent"], "%", 4)))
        for key, delta in d["per_client"].items():
            if delta["cycles"]:
                print("  client {} | {cycles} / {total} reference ticks | capacity {capacity}".format(
                    key, **delta))
        for flag in d["flags"]:
            print("  !", flag)
    for flag in flags:
        print("!", flag)
    print("RCS is per target. Frame times require --frames CSV.")


def analyze_frames(stream):
    # One active, consecutive, single-output trace. No inferred frames from fdinfo.
    reader = csv.DictReader(stream, strict=True)
    columns = ("present_ns", "glass_gpu_ns", "render_ns")
    if not reader.fieldnames or not any(k in reader.fieldnames for k in columns):
        raise ValueError("CSV needs present_ns, glass_gpu_ns and/or render_ns")
    if len(reader.fieldnames) != len(set(reader.fieldnames)):
        raise ValueError("duplicate CSV column")
    values = {k: [] for k in columns if k in reader.fieldnames}
    for row in reader:
        if None in row:
            raise ValueError(f"extra CSV fields at line {reader.line_num}")
        for name, series in values.items():
            n = number(row[name])
            if n is None or not 0 <= n < 2**64:
                raise ValueError(f"invalid {name} at line {reader.line_num}")
            if name == "present_ns" and series and n <= series[-1]:
                raise ValueError(f"non-increasing present_ns at line {reader.line_num}")
            series.append(n)
    out = {}
    for name, series in values.items():
        if name == "present_ns":
            series = [b - a for a, b in zip(series, series[1:])]
            name = "present_interval_ns"
        if not series:
            raise ValueError("insufficient frame samples")
        series.sort()
        n = len(series)
        stats = {"n": n, "max_ms": series[-1] / 1e6}
        for p in (50, 95, 99):
            stats[f"p{p}_ms"] = series[math.ceil(p * n / 100) - 1] / 1e6
        if name == "present_interval_ns":
            stats["gaps_over_25ms"] = sum(v > 25000000 for v in series)
        if name == "render_ns":
            stats["over_60Hz_budget"] = sum(v * 60 > 1000000000 for v in series)
        out[name] = stats
    return out


def main():
    p = argparse.ArgumentParser(prog="measure_power.sh",
        description="Observe the running session without changing it, or summarize an active-frame CSV.")
    p.add_argument("seconds", type=float, nargs="?", help="sample duration (default 5 s)")
    p.add_argument("-i", "--interval", type=float, default=1, help="sensor interval in seconds (default 1)")
    p.add_argument("--card", help="select an xe card such as card1")
    p.add_argument("--pid", action="append", type=int, help="limit target processes to these PIDs (repeatable)")
    p.add_argument("--json", action="store_true", help="include raw samples and endpoint counters as JSON")
    p.add_argument("--frames", metavar="CSV", help="offline only, read present_ns, glass_gpu_ns and/or render_ns, or - for stdin")
    args = p.parse_args()
    try:
        if args.frames is not None:
            if args.seconds is not None or args.card or args.pid or args.interval != 1:
                p.error("--frames is an offline mode, omit live sampling options")
            if args.frames == "-":
                data = analyze_frames(sys.stdin)
            else:
                with open(args.frames, newline="", encoding="utf-8-sig") as stream:
                    data = analyze_frames(stream)
            if args.json:
                print(json.dumps(data))
            else:
                for name, stats in data.items():
                    print(name, " ".join(f"{k}={v}" for k, v in stats.items()))
            return
        args.seconds = 5 if args.seconds is None else args.seconds
        if not 0.25 <= args.seconds <= 86400 or not 0.25 <= args.interval <= 86400:
            p.error("duration and interval must each be 0.25 to 86400 seconds")
        if args.pid and min(args.pid) <= 0:
            p.error("PIDs must be positive")
        measure(args)
    except (OSError, ValueError, csv.Error) as error:
        p.error(str(error))
    except KeyboardInterrupt:
        sys.exit(130)


if __name__ == "__main__":
    main()
' "$@"
