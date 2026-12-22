"""Replicate Windows x64 VM costs. Rotate and reverse the order of geometries."""
import csv
from pathlib import Path
from statistics import median, quantiles
import subprocess
import sys

CASES = ((1, 2), (1, 0), (16, 0), (256, 0), (512, 0), (1024, 0))
# Keep a full 4 MiB forward range free for every owner. Vary only the
# distance to the next start in one larger diagnostic reservation.
SPACING = tuple((s, 0) for s in (1024, 1025, 1027, 1040, 1088, 2048))
FIELDS = "turn n stride pages independent phase private working_set faults ns".split()
PHASES = ["reserve", "commit", "touch_one", "touch_all"] + ["hot"] * 7 + ["decommit", "release"]


def plan(cases=CASES):
    for turn in range(2 * len(cases)):
        i = turn % len(cases)
        order = cases[i:] + cases[:i]
        for step, kind in order if turn < len(cases) else order[::-1]:
            yield turn, step, kind


def measure(build, out, cases=CASES):
    out.mkdir()
    with (out / "repeat_stride.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(FIELDS)
        for turn, step, kind in plan(cases):
            result = subprocess.check_output([build / "stride.exe", "32768", str(step), "1", str(kind)], text=True)
            head, *rows = csv.reader(result.splitlines())
            assert head == FIELDS[1:] and len(rows) == len(PHASES)
            for row in rows:
                w.writerow([turn, *row])
            f.flush()


def summarize(path, cases=CASES):
    samples = {}
    with path.open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == FIELDS
        for turn, step, kind in plan(cases):
            run = []
            for phase in PHASES:
                row = next(rows)
                assert len(row) == len(FIELDS)
                assert row[:6] == [str(turn), "32768", str(4096 * step), "1", str(kind), phase]
                run.append(list(map(float, row[6:])))
            commit = run[1][-1]
            touch = run[2][-1]
            assert all(r[-1] > 0 for r in run[1:12]) and run[1][0] >= 128 * 2**20
            samples.setdefault((step, kind), []).append((commit, touch, commit + touch,
                median(v[-1] for v in run[4:11]), run[1][0] / 2**20, run[2][1] / 2**20, run[1][2]))
        assert next(rows, None) is None
    names = "commit_ns touch_ns activation_ns hot_ns private_mib resident_mib commit_faults".split()
    table = ["stride kind metric median q1 q3 processes".split()]
    for (step, kind), runs in sorted(samples.items()):
        assert len(runs) == 2 * len(cases)
        for key, col in zip(names, zip(*runs), strict=True):
            q1, _, q3 = quantiles(col, method="inclusive")
            table.append([4096 * step, kind, key, *(round(x, 3) for x in (median(col), q1, q3)), len(col)])
    return table


if __name__ == "__main__":
    if not __debug__ or not (len(sys.argv) == 3 or (len(sys.argv) == 4 and sys.argv[3] == "--spacing")):
        sys.exit("repeat_stride.py STRIDE_BUILD NEW_DIRECTORY [--spacing]")
    build, out = map(Path, sys.argv[1:3])
    cases = SPACING if len(sys.argv) == 4 else CASES
    measure(build, out, cases)
    with (out / "repeat_stride_summary.csv").open("x", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(summarize(out / "repeat_stride.csv", cases))
