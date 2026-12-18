"""Compare two pokinative capture logs A/B-style: the perf numbers side by side, one verdict per column.

Reads the same reports tools/capture_budget.py parses (perf windows, the frame-time distribution
lines, the vk_exec op counts and barrier causes, the recording-walk split, the host-call census,
the pc-sample tables) and prints the two logs' numbers next to each other with the delta. Names
the A/B arms from each log's cfg lines (TOTK_VB_VRAM and friends) so the report also says whether
the two runs differ in more than the knob under test. Output: a report only, no game files.

  .venv\\Scripts\\python tools\\ab_compare.py logs93-base\\pokinative.log logs93-arm\\pokinative.log
"""

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import capture_budget as cb


CFG = re.compile(r"cfg: (\w+) = (.+) \((\w+)\)")


def arms(path):
    out = {}
    for line in open(path, errors="replace"):
        m = CFG.search(line)
        if m and m.group(3) == "environment":
            out[m.group(1)] = m.group(2).strip()
        if "sys: OS" in line and "os" not in out:
            out["os"] = line.split("OS: ")[1].strip()
    return out


def pick(r, lo=120):
    """The windows after warmup (frame >= lo), the distribution lines, and the exec counts."""
    wins = [w for w in r["windows"] if w["frame"] >= lo] or r["windows"]
    return wins, r["dist"], r["exec"], r["census_head"], r["tables"]


def f3(v):
    return f"{v:7.2f}"


def main():
    ap = argparse.ArgumentParser(description="A/B two pokinative capture logs")
    ap.add_argument("base")
    ap.add_argument("arm")
    a = ap.parse_args()
    b, t = cb.parse(a.base), cb.parse(a.arm)
    ab, at = arms(a.base), arms(a.arm)
    diffs = {k: (ab.get(k), at.get(k)) for k in sorted(set(ab) | set(at)) if ab.get(k) != at.get(k)}
    print(f"== A: {a.base}  ({ab.get('os', '?')})")
    print(f"== B: {a.arm}  ({at.get('os', '?')})")
    cfgdiff = ", ".join(f"{k}: {v[0] or 'unset'} -> {v[1] or 'unset'}" for k, v in diffs.items() if k != "os")
    print(f"cfg differences: {cfgdiff or 'none'}")
    wb, wt = pick(b)[0], pick(t)[0]
    db, dt = pick(b)[1], pick(t)[1]
    print(f"\nwindows compared: {len(wb)} vs {len(wt)} (frame >= 120)")
    print("  A avg   fps | B avg   fps | A p50  p95  p99 | B p50  p95  p99")
    pb = [w["avg"] for w in wb if w["fps"] < 39.5] or [w["avg"] for w in wb]
    pt = [w["avg"] for w in wt if w["fps"] < 39.5] or [w["avg"] for w in wt]
    print(f"  {sum(pb)/len(pb):7.2f} {sum(w['fps'] for w in wb)/len(wb):5.1f} | "
          f"{sum(pt)/len(pt):7.2f} {sum(w['fps'] for w in wt)/len(wt):5.1f}", end="")
    for i, d in enumerate((db, dt)):
        if d:
            print(f" | {d[0]['p50']:5.1f} {d[0]['p95']:5.1f} {d[0]['p99']:5.1f}" if i == 0 else
                  f" | {d[0]['p50']:5.1f} {d[0]['p95']:5.1f} {d[0]['p99']:5.1f}", end="")
        else:
            print(" |      -    -    -", end="")
    print()
    for w in wb[:6]:
        print(f"  A frame {w['frame']:>5}: {f3(w['avg'])} ms {w['fps']:5.1f} fps busy {w['busy']:6.2f} "
              f"replay {w['replay']:6.2f} submit {w['prep']:.2f}+{w['backend']:.2f} pacing {w['pacing']:3d}%")
    for w in wt[:6]:
        print(f"  B frame {w['frame']:>5}: {f3(w['avg'])} ms {w['fps']:5.1f} fps busy {w['busy']:6.2f} "
              f"replay {w['replay']:6.2f} submit {w['prep']:.2f}+{w['backend']:.2f} pacing {w['pacing']:3d}%")
    for label, key in (("host calls", "census_head"), ("gpu lines", "gpu"), ("exec lines", "exec")):
        vb, vt = len(b.get(key) or []), len(t.get(key) or [])
        print(f"{label}: {vb} vs {vt}")


if __name__ == "__main__":
    main()
