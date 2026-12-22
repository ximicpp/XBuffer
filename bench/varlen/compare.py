"""Run two varlen binaries in alternating order and keep all paired samples."""

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess


def pin(cpu):
    if os.name == "nt":
        import ctypes
        if not 0 <= cpu < 8 * ctypes.sizeof(ctypes.c_size_t):
            raise ValueError("CPU outside the current processor group")
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        if not kernel.SetProcessAffinityMask(ctypes.c_void_p(-1), ctypes.c_size_t(1 << cpu)):
            raise ctypes.WinError(ctypes.get_last_error())
    elif hasattr(os, "sched_setaffinity"):
        os.sched_setaffinity(0, {cpu})
    else:
        raise ValueError("CPU selection unavailable on this host")


def run(binary, ms):
    output = subprocess.check_output([binary, str(ms)], text=True)
    times, traces = {}, []
    lines = output.splitlines()
    mode = lines[0].split()
    if mode not in (["no_exceptions", "0"], ["no_exceptions", "1"]):
        raise ValueError("unexpected benchmark version")
    for line in lines[1:]:
        fields = line.split()
        if fields[0] == "trace":
            traces.append(list(map(int, fields[1:])))
        elif fields[0] == "time":
            _, name, _, elapsed, reps, batch, checksum = fields
            times[name] = list(map(int, (elapsed, reps, batch, checksum)))
        else:
            raise ValueError(line)
    if not times:
        raise ValueError("empty timing output")
    return {"no_exceptions": int(mode[1]), "timings": times, "traces": traces}


def signature(result):
    return result["no_exceptions"], {k: v[2:] for k, v in result["timings"].items()}


def ns(result, name):
    elapsed, reps, batch, _ = result["timings"][name]
    return elapsed / (reps * batch)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path, help="prefix for the JSON and CSV files")
    parser.add_argument("--pairs", type=int, default=12)
    parser.add_argument("--ms", type=int, default=25, help="minimum time per case per process")
    parser.add_argument("--cpu", type=int, help="pin the runner and its children to this logical CPU")
    args = parser.parse_args()
    if args.pairs < 2 or args.pairs % 2 or args.ms <= 0:
        parser.error("use a positive even number of pairs and a positive duration")
    if args.cpu is not None:
        pin(args.cpu)
    binaries = [args.baseline.resolve(), args.candidate.resolve()]
    probes = [run(binary, 0) for binary in binaries]
    gold = signature(probes[0])
    if signature(probes[1]) != gold:
        raise ValueError("exception mode, cases, batches or checksums differ")
    samples = []
    for i in range(args.pairs):
        order = [i % 2, 1 - i % 2]
        pair = [None, None]
        for side in order:
            pair[side] = run(binaries[side], args.ms)
            if signature(pair[side]) != gold:
                raise ValueError(f"unexpected result in pair {i}, side {side}")
        samples.append(pair)
    report = {
        "sha256": [hashlib.sha256(p.read_bytes()).hexdigest() for p in binaries],
        "ms": args.ms,
        "cpu": args.cpu,
        "order": "AB,BA alternating. Stored as [baseline,candidate].",
        "probes": probes,
        "samples": samples,
    }
    args.output.with_suffix(".json").write_text(json.dumps(report, indent=2), encoding="utf8")
    with args.output.with_suffix(".csv").open("w", newline="", encoding="utf8") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow(["case", "base_ns", "candidate_ns", "paired_pct", "p25", "p75", "wins", "pairs"])
        for name in probes[0]["timings"]:
            a = [ns(left, name) for left, _ in samples]
            b = [ns(right, name) for _, right in samples]
            change = [100 * (y / x - 1) for x, y in zip(a, b)]
            q1, median, q3 = statistics.quantiles(change, n=4, method="inclusive")
            values = [statistics.median(a), statistics.median(b), median, q1, q3]
            writer.writerow([name, *(f"{v:.2f}" for v in values), sum(x < 0 for x in change), len(change)])
            print(f"{name:16} {values[0]:9.2f} -> {values[1]:9.2f} ns  {median:+6.2f}%")


if __name__ == "__main__":
    main()
