"""Turn a pokinative capture log into the CPU-time budget: where the time went, as a report.

Parses one pokinative.log (or several) and prints, per log:

  perf windows   every `perf: frame N` line condensed: interval fps, max frame, render busy, replay,
                 submit prepare/backend, the blocked shares, and the `bound:` verdict.
  host census    the `host calls:` table kept as printed (slowest first), plus the timed share of each
                 row against the summed window.
  pc samples     the presenting, all-threads and frame-chain tables with their sample totals, plus the
                 stale-pin and first-instruction lines.
  slow frames    every `pc-samples: the X ms frame` report with its other-threads and frame-chain windows.
  submit totals  the run-wide `submit path` line against the presenting samples, so the shares read
                 correctly (the presenting share is over unblocked samples only).

Addresses print as the log named them. Naming what an address means is tools/calls.py (static calls of the
function that contains it) and tools/symbolize.py (dynamic symbols). The tool reads logs only, never game
files, so its output is safe to share like every other report.

  .venv\\Scripts\\python tools\\capture_budget.py logs90/pokinative.log
"""

import argparse
import re
import sys


PERF = re.compile(r"perf: frame (\d+): interval avg ([\d.]+) ms max ([\d.]+) ms \(([\d.]+) fps\); "
                  r"render thread blocked: pacing (\d+)% fence (\d+)% drain (\d+)% pipeline build (\d+)% "
                  r"shader xlate (\d+)% texture (\d+)% \(astc (\d+)%\);.*?render busy avg ([\d.]+) ms; "
                  r"replay avg ([\d.]+) ms; submit: prepare ([\d.]+) ms, backend ([\d.]+) ms")
PERF_GPU = re.compile(r"perf: frame (\d+): gpu avg ([\d.]+) ms \((\d+) parts timed, \d+ not\); "
                      r"fence wait per frame: render thread ([\d.]+) ms, other threads ([\d.]+) ms; "
                      r"vram (\d+) of (\d+) MiB")
PERF_DIST = re.compile(r"perf: last ([\d.]+) s: (\d+) frames, avg ([\d.]+) ms, p50 ([\d.]+) p95 ([\d.]+) p99 ([\d.]+) "
                       r"max ([\d.]+); over 25 ms (\d+), over 33 ms (\d+), over 50 ms (\d+), over 100 ms (\d+)")
BOUND = re.compile(r"bound: (\w+)|bound (\w+)")


def bound_of(line):
    m = re.search(r"bound: (\w+)", line)
    return m.group(1) if m else "?"
CENSUS = re.compile(r"host calls: (\d+) in (\d+) of (\d+) host functions")
CENSUS_ROW = re.compile(r"^  +(\d+) +([\d.]+) ms  (.+)$")
CENSUS_ROW_NTIME = re.compile(r"^  +(\d+)  (.+)$")
PC_TABLE = re.compile(r"pc-samples: (all threads, (\d+) samples|frame chains, (\d+) samples over stack depth|"
                      r"(\d+) of the presenting thread over ([\d.]+) s)")
PC_ROW = re.compile(r"^  +([\d.]+)%  (.+)$")
STALE = re.compile(r"pc-samples: (\d+) more samples sat on host-function addresses")
FIRSTI = re.compile(r"pc-samples: (\d+) of (\d+) lifted samples sat at a function's first instruction")
SLOW = re.compile(r"pc-samples: the ([\d.]+) ms frame ran (\d+) samples on the presenting thread")
OTHER = re.compile(r"pc-samples:   the same window, other threads: (\d+) samples")
OTHER_FRAMES = re.compile(r"pc-samples:   the same window, frame chains: (\d+) samples")
SUBMIT_ALL = re.compile(r"the run's submit path: prepare ([\d.]+) ms, backend ([\d.]+) ms")


def parse(path):
    out = {"path": path, "windows": [], "census": [], "census_head": None, "presenting": None,
           "tables": [], "slow": [], "stale": None, "firsti": None, "submit_all": None, "trace": None,
           "os": None, "exec": [], "gpu": [], "dist": []}
    mode = None
    for line in open(path, errors="replace"):
        if line.startswith("[host] "):
            line = line[7:]   # rt_log's prefix: every matcher and stored row below wants the message only
        s = line.rstrip()
        if s.startswith("vk_exec:"):
            out["exec"].append(s)
            continue
        if mode == "census":
            m = CENSUS_ROW.match(line) or CENSUS_ROW_NTIME.match(line)
            if m:
                out["census"].append(line.rstrip())
                continue
            mode = None
        if mode in ("presenting", "all", "chains", "other", "otherframes"):
            m = PC_ROW.match(line)
            if m:
                out["tables"][-1]["rows"].append(line.rstrip())
                continue
            mode = None
        if mode == "slow":
            m = PC_ROW.match(line)
            if m:
                out["slow"][-1]["rows"].append(line.rstrip())
                continue
            mode = None
        if "cfg: TRACE" in line and not out["trace"]:
            out["trace"] = line.split("TRACE = ")[1].split(" (")[0]
        if "sys: OS" in line and not out["os"]:
            out["os"] = line.split("OS: ")[1].strip()
        m = PERF.search(line)
        if m:
            out["windows"].append({"frame": int(m.group(1)),
                                   "avg": float(m.group(2)), "max": float(m.group(3)),
                                   "fps": float(m.group(4)),
                                   "pacing": int(m.group(5)), "busy": float(m.group(12)),
                                   "replay": float(m.group(13)), "prep": float(m.group(14)),
                                   "backend": float(m.group(15)), "bound": bound_of(line)})
            continue
        m = PERF_GPU.search(line)
        if m:
            out["gpu"].append({"frame": int(m.group(1)), "gpu": float(m.group(2)), "parts": int(m.group(3)),
                               "fence": float(m.group(4)), "other_fence": float(m.group(5)),
                               "vram": int(m.group(6)), "vram_max": int(m.group(7))})
            continue
        m = PERF_DIST.search(line)
        if m:
            out["dist"].append({"s": float(m.group(1)), "n": int(m.group(2)), "avg": float(m.group(3)),
                                "p50": float(m.group(4)), "p95": float(m.group(5)), "p99": float(m.group(6)),
                                "max": float(m.group(7)),
                                "over": [int(m.group(i)) for i in (8, 9, 10, 11)]})
            continue
        m = CENSUS.search(line)
        if m:
            out["census_head"] = (int(m.group(1)), int(m.group(2)), int(m.group(3)))
            mode = "census"
            continue
        m = SLOW.search(line)
        if m:
            out["slow"].append({"ms": float(m.group(1)), "n": int(m.group(2)), "rows": []})
            mode = "slow"
            continue
        m = OTHER.search(line)
        if m:
            out["tables"].append({"kind": "other", "n": int(m.group(1)), "rows": []})
            mode = "other"
            continue
        m = OTHER_FRAMES.search(line)
        if m:
            out["tables"].append({"kind": "chains-window", "n": int(m.group(1)), "rows": []})
            mode = "otherframes"
            continue
        m = PC_TABLE.search(line)
        if m:
            if m.group(2):
                kind, n = "all", int(m.group(2))
            elif m.group(3):
                kind, n = "chains", int(m.group(3))
            else:
                kind, n = "presenting", int(m.group(4))
            out["tables"].append({"kind": kind, "n": n, "rows": []})
            mode = {"presenting": "presenting", "all": "all", "chains": "chains"}[kind]
            continue
        m = STALE.search(line)
        if m:
            out["stale"] = int(m.group(1))
        m = FIRSTI.search(line)
        if m:
            out["firsti"] = (int(m.group(1)), int(m.group(2)))
        m = SUBMIT_ALL.search(line)
        if m:
            out["submit_all"] = (float(m.group(1)), float(m.group(2)))
    return out


def report(r):
    print(f"== {r['path']}  trace {r['trace']}  {r['os'] or ''}")
    if r["windows"]:
        print("perf windows (interval avg ms / fps / max ms / busy ms / replay ms / submit prep+backend ms / "
              "pacing% / bound):")
        gpub = {w["frame"]: w for w in r["gpu"]}
        for w in r["windows"]:
            g = gpub.get(w["frame"])
            gs = (f" gpu {g['gpu']:6.2f} ms ({g['parts']} parts), fence {g['fence']:.2f}+{g['other_fence']:.2f}, "
                  f"vram {g['vram']} MiB") if g else ""
            print(f"  frame {w['frame']:>5}:{gs}  {w['avg']:7.2f} ms {w['fps']:5.1f} fps  max {w['max']:8.2f}  "
                  f"busy {w['busy']:6.2f}  replay {w['replay']:5.2f}  submit {w['prep']:.2f}+{w['backend']:.2f}  "
                  f"pacing {w['pacing']:3d}%  bound {w['bound']}")
        warm = [w for w in r["windows"] if w["frame"] >= 120]
        if warm:
            print(f"  frames >= 120: fps {min(w['fps'] for w in warm):.1f}-{max(w['fps'] for w in warm):.1f}, "
                  f"busy {min(w['busy'] for w in warm):.2f}-{max(w['busy'] for w in warm):.2f} ms")
    for d in r["dist"]:
        print(f"frame dist, last {d['s']:.1f} s: {d['n']} frames, avg {d['avg']:.1f} ms, p50 {d['p50']:.1f} "
              f"p95 {d['p95']:.1f} p99 {d['p99']:.1f} max {d['max']:.1f}; over 25/33/50/100 ms: "
              f"{d['over'][0]}/{d['over'][1]}/{d['over'][2]}/{d['over'][3]}")
    if r["census_head"]:
        total, used, slots = r["census_head"]
        print(f"host calls: {total} in {used} of {slots} functions, slowest first:")
        for row in r["census"]:
            print(" ", row.strip())
    for t in r["tables"]:
        label = {"presenting": "presenting thread", "all": "all threads", "chains": "frame chains",
                 "other": "long-frame window, other threads", "chains-window": "long-frame window, frame chains"}[t["kind"]]
        print(f"pc samples, {label}, {t['n']} samples:")
        for row in t["rows"]:
            print(" ", row.strip())
    for s in r["slow"]:
        print(f"slow frame {s['ms']:.1f} ms ({s['n']} presenting samples):")
        for row in s["rows"]:
            print(" ", row.strip())
    if r["stale"] is not None:
        print(f"stale-pc samples dropped: {r['stale']}")
    if r["firsti"]:
        print(f"lifted samples at first instruction: {r['firsti'][0]} of {r['firsti'][1]}")
    if r["submit_all"]:
        print(f"run-wide submit path: prepare {r['submit_all'][0]:.1f} ms, backend {r['submit_all'][1]:.1f} ms")
    for line in r["exec"]:
        print(line)
    print()


def main():
    ap = argparse.ArgumentParser(description="CPU-time budget from one or more pokinative capture logs")
    ap.add_argument("logs", nargs="+")
    a = ap.parse_args()
    for path in a.logs:
        try:
            report(parse(path))
        except OSError as e:
            print(f"{path}: {e}", file=sys.stderr)


if __name__ == "__main__":
    main()
