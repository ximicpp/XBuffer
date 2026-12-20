"""Compare three fixed-base revisions on one MSVC x64 host. Use --g11 for review/G10/G11."""
import argparse
import csv
import itertools
import json
from pathlib import Path
from statistics import median

import review_stable as bench


TAGS = ("g9", "review", "g10")


def extract(suite, rows, mode, trace):
    if suite == "stable":
        assert rows[0] == ["exceptions", str(int(mode == "on"))]
        assert next(q for q in rows if q[0] == "pool")[1:3] == ["807", "1"]
        cases = [q for q in rows if q[0] == "time"]
        assert len(cases) == len({q[1] for q in cases}) == 13
        for q in cases:
            assert int(q[6]) == (808 if q[1] in ("create", "destroy") else 101)
            yield q[1], "p50 p95", q[2:4]
    else:
        expected = {(q[1], q[2]): int(q[6]) for q in trace if q[3] == "1024"}
        assert len(rows) == len(expected) == 4 and {tuple(q[1:3]) for q in rows} == set(expected)
        for q in rows:
            assert q[0] == "time" and int(q[3]) == 151 and int(q[7]) == 151 * expected[q[1], q[2]]
            case = ("skew" if q[1] == "1" else "even") + ("_cold" if q[2] == "1" else "_warm")
            yield case, "p50 p95 p99 grow_p50 grow_p95 grow_p99", q[4:7] + q[8:11]


def measure(build, out, cpu, tags=TAGS):
    bench.pin(cpu)
    meta = json.loads((build / "manifest.json").read_text())
    assert len(meta["images"]) == 48
    for exe, (sha, _) in meta["images"].items():
        assert bench.digest(build / exe) == sha
    assert set(meta["headers"]) == set(tags)
    for prefix in ("", "skew_"):
        assert meta["traces"][prefix + tags[1]] == meta["traces"][prefix + tags[2]]
    out.mkdir()
    records, samples = [], {}
    # Six orders at each of four code placements. Every version runs first,
    # second and last equally often. No concurrent build or timing processes.
    orders = list(itertools.permutations(tags))
    for i in range(24):
        pad = bench.PADS[i % 4]
        order = orders[(i // 4 + i % 4) % len(orders)]
        for mode in (bench.MODES if i % 2 == 0 else bench.MODES[::-1]):
            for suite in ("stable", "skew"):
                for tag in order:
                    exe = build / f"{suite}_{tag}_{mode}_{pad}.exe"
                    rows = bench.rows(exe, suite, 101 if suite == "stable" else 151)
                    records.append([i, pad, mode, suite, tag, rows])
                    for case, stats, values in extract(suite, rows, mode, meta["traces"]["skew_" + tag]):
                        for stat, value in zip(stats.split(), values, strict=True):
                            samples.setdefault((mode, case, stat), {}).setdefault(tag, []).append(float(value))
        print(tags[-1].upper(), "round", i + 1, flush=True)
    (out / "raw.json").write_text(json.dumps(dict(cpu=cpu, manifest=meta, records=records)))
    with (out / "timings.csv").open("w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["exceptions", "case", "stat", *(tag + "_ns" for tag in tags),
                    "paired_pct", "wins", "ties", "pairs", "pad0", "pad1", "pad16", "pad32"])
        for key, table in samples.items():
            a, b, c = [table[tag] for tag in tags]
            assert len(a) == len(b) == len(c) == 24 and min(a + b + c) > 0
            pct = [100 * (y / x - 1) for x, y in zip(b, c)]
            pads = [round(median(pct[p::4]), 3) for p in range(4)]
            w.writerow([*key, *(round(median(v), 4) for v in (a, b, c)), round(median(pct), 3),
                        sum(v < 0 for v in pct), pct.count(0), len(pct), *pads])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--g11", action="store_true", help="use review, G10 and G11, in that order")
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", type=Path, nargs=3, metavar=("REFERENCE", "BASE", "CANDIDATE"))
    action.add_argument("--out", type=Path)
    parser.add_argument("--cpu", type=int, default=6)
    args = parser.parse_args()
    if not __debug__:
        parser.error("run with Python assertions enabled")
    tags = ("review", "g10", "g11") if args.g11 else TAGS
    if args.prepare:
        bench.prepare(args.build.resolve(), args.prepare, tags)
    else:
        measure(args.build.resolve(), args.out, args.cpu, tags)
