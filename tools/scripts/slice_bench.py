#!/usr/bin/env python3
"""The slice's benchmark (VCH-170, docs/research/spikes/perf/README.md): flies the scripted session
(VEACH_SLICE_BENCH, apps/slice/src/bench.cpp) through tools/scripts/bench.sh and prints, per scene and per segment,
the frame, CPU and GPU milliseconds (average, 99th percentile, maximum) from the engine's VEACH_FRAME_CSV rows.

  tools/scripts/slice_bench.py                         # every scene, headless, build/release
  tools/scripts/slice_bench.py --window --scenes flight
  tools/scripts/slice_bench.py --report out/            # only summarize CSVs written before

frame_ms is wall clock from one frame's start to the next (waits and pacing included); cpu_ms is the main thread's
work (the frame minus GPU waits and pacing); gpu_ms is the GPU's time for the last completed frame.
"""
import argparse
import csv
import math
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCENES = {
    "flight": ("scripts/slice.luau", "flight"),
    "coast": ("scripts/slice_coast.luau", "low"),
    "storm": ("scripts/slice_storm.luau", "low"),
    "canyon": ("scripts/slice_canyon.luau", "low"),
    "warp": ("scripts/slice.luau", "warp"),
}


def percentile(values, p):
    if not values:
        return 0.0
    v = sorted(values)
    k = min(len(v) - 1, max(0, math.ceil(p / 100.0 * len(v)) - 1))
    return v[k]


def summarize(path, skip=2):
    rows = list(csv.DictReader(open(path)))
    # The first frames load the scene; a killed run may leave a cut last row.
    rows = [r for r in rows if r["label"] is not None and int(r["frame"]) > skip]
    segments = {}
    order = []
    for r in rows:
        label = r["label"] or "(none)"
        if label not in segments:
            segments[label] = []
            order.append(label)
        segments[label].append(r)
    out = []
    for label in order + ["all"]:
        rs = rows if label == "all" else segments[label]
        if not rs:
            continue
        line = {"segment": label, "frames": len(rs)}
        for key in ("frame_ms", "cpu_ms", "gpu_ms"):
            vals = [float(r[key]) for r in rs]
            line[key] = (sum(vals) / len(vals), percentile(vals, 99), max(vals))
        line["steps"] = sum(int(r["steps"]) for r in rs)
        out.append(line)
    return out


def print_table(scene, lines):
    print(f"\n### {scene}\n")
    print("| segment | frames | frame avg / p99 / max ms | CPU avg / p99 / max ms | GPU avg / p99 / max ms | fps |")
    print("|---|---:|---|---|---|---:|")
    for l in lines:
        f, c, g = l["frame_ms"], l["cpu_ms"], l["gpu_ms"]
        fps = 1000.0 / f[0] if f[0] > 0 else 0.0
        print(f"| {l['segment']} | {l['frames']} | {f[0]:.1f} / {f[1]:.1f} / {f[2]:.1f} | "
              f"{c[0]:.1f} / {c[1]:.1f} / {c[2]:.1f} | {g[0]:.1f} / {g[1]:.1f} / {g[2]:.1f} | {fps:.0f} |")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default=str(ROOT / "build/release"))
    ap.add_argument("--out", default=str(ROOT / "build/slice-bench"))
    ap.add_argument("--scenes", default=",".join(SCENES))
    ap.add_argument("--window", action="store_true", help="windowed (2560x1440, paced) instead of headless")
    ap.add_argument("--report", action="store_true", help="only summarize the CSVs already in --out")
    args = ap.parse_args()
    out = pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    app = pathlib.Path(args.build) / "apps/slice/veach-slice"
    status = 0
    for scene in args.scenes.split(","):
        script, route = SCENES[scene]
        csv_path = out / f"{scene}.csv"
        if not args.report:
            env = dict(os.environ, VEACH_SLICE_BENCH=route, VEACH_FRAME_CSV=str(csv_path))
            mode = ["--window"] if args.window else ["--headless"]
            cmd = [str(ROOT / "tools/scripts/bench.sh"), str(app), *mode, "--rhi", "metal", "--script", script]
            with open(out / f"{scene}.log", "w") as log:
                code = subprocess.call(cmd, env=env, stdout=log, stderr=subprocess.STDOUT)
            loads = [l.strip() for l in open(out / f"{scene}.log") if l.startswith("bench: load")]
            print(f"{scene}: exit {code}; {'; '.join(loads)}", file=sys.stderr)
            status = status or code
        print_table(scene, summarize(csv_path))
    return status


if __name__ == "__main__":
    sys.exit(main())
