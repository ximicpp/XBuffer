"""Run stable.cpp on one logical processor, rotating process order."""

import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from compare import pin


def run(binary, mode, n):
    proc = subprocess.run([Path(binary).resolve(), mode, str(n)], check=True, capture_output=True, text=True)
    return list(csv.reader(proc.stdout.splitlines()))


def write(path, header, rows):
    with path.open("w", newline="", encoding="utf8") as f:
        csv.writer(f, lineterminator="\n").writerows([header.split(), *rows])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("builds", nargs="+", help="tag=timing.exe or tag=timing.exe,counting.exe")
    parser.add_argument("--cpu", type=int, default=6)
    parser.add_argument("--samples", type=int, default=151)
    parser.add_argument("--rounds", type=int, default=9)
    parser.add_argument("--modes", nargs="+", default="slot direct auto shared miss one trim keep local".split())
    args = parser.parse_args()
    pin(args.cpu)
    args.output.mkdir()
    builds = {s.split("=")[0]: s.split("=")[1].split(",") for s in args.builds}
    pairs = [(tag, mode) for mode in args.modes for tag in builds]
    traces, raw, series, cold = [], [], {}, {}
    for tag, mode in pairs:
        if len(builds[tag]) == 2:
            for row in run(builds[tag][1], mode, 0):
                if row[0] == "trace":
                    traces.append([tag, mode, *row[1:]])
    for i in range(args.rounds):
        order = pairs[i % len(pairs):] + pairs[:i % len(pairs)]
        for tag, mode in order[::1 if i % 2 == 0 else -1]:
            rows = run(builds[tag][0], mode, args.samples)
            raw.append([i, tag, mode, rows])
            for key, *r in rows:
                if key == "time":
                    name, p50, p95, batch, ops, samples = r
                    series.setdefault((tag, mode, name, batch, ops, samples), []).append((float(p50), float(p95)))
                elif key == "cold":
                    cold.setdefault((tag, mode), []).append(tuple(map(float, r)))
                elif key == "pool":
                    hits, misses = map(int, r[:2])
                    n = args.samples * 8
                    if mode in ("shared", "one", "trim", "keep", "local"):
                        assert (hits, misses) == (n - 1, 1)
                    elif mode == "miss":
                        assert (hits, misses) == (0, n)
        print("round", i + 1, flush=True)
    (args.output / "raw.json").write_text(json.dumps(raw), encoding="utf8")
    timings = []
    for key, values in series.items():
        assert len(values) == args.rounds
        p50, p95 = map(median, zip(*values))
        timings.append([*key, round(p50, 3), round(p95, 3), round(1000 * int(key[4]) / p50, 3)])
    write(args.output / "timings.csv", "build mode case batch ops samples p50_ns p95_ns Mops_s", timings)
    write(args.output / "cold.csv", "build mode create_ns destroy_ns",
          [[*k, *map(median, zip(*v))] for k, v in cold.items()])
    if traces:
        write(args.output / "traces.csv",
              "build mode case pass grows commits commit_bytes moves whole_bytes local_moves local_bytes "
              "layouts zeroed used logical accessible reserved mapped idle_accessible idle_mapped", traces)


if __name__ == "__main__":
    main()
