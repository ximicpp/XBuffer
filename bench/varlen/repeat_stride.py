"""Replicate Windows x64 VM costs. Rotate and reverse the order of geometries."""
import csv
from pathlib import Path
from statistics import median, quantiles
import subprocess
import sys

CASES = ((1, 2), (1, 0), (16, 0), (256, 0), (512, 0), (1024, 0))
FIELDS = "turn n stride pages independent phase private working_set faults ns".split()
PHASES = ["reserve", "commit", "touch_one", "touch_all"] + ["hot"] * 7 + ["decommit", "release"]


def plan():
    for turn in range(2 * len(CASES)):
        i = turn % len(CASES)
        order = CASES[i:] + CASES[:i]
        for step, kind in order if turn < len(CASES) else order[::-1]:
            yield turn, step, kind


def measure(build, out):
    out.mkdir()
    with (out / "repeat_stride.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(FIELDS)
        for turn, step, kind in plan():
            result = subprocess.check_output([build / "stride.exe", "32768", str(step), "1", str(kind)], text=True)
            head, *rows = csv.reader(result.splitlines())
            assert head == FIELDS[1:] and len(rows) == len(PHASES)
            for row in rows:
                w.writerow([turn, *row])
            f.flush()


def summarize(path):
    samples = {}
    with path.open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == FIELDS
        for turn, step, kind in plan():
            run = []
            for phase in PHASES:
                row = next(rows)
                assert row[:6] == [str(turn), "32768", str(4096 * step), "1", str(kind), phase]
                run.append(list(map(float, row[6:])))
            commit = run[1][-1]
            touch = run[2][-1]
            assert commit > 0 and touch > 0 and run[1][0] >= 128 * 2**20
            samples.setdefault((step, kind), []).append((commit, touch, commit + touch,
                median(v[-1] for v in run[4:11]), run[1][0] / 2**20, run[2][1] / 2**20, run[1][2]))
        assert next(rows, None) is None
    names = "commit_ns touch_ns activation_ns hot_ns private_mib resident_mib commit_faults".split()
    table = ["stride kind metric median q1 q3 processes".split()]
    for (step, kind), runs in sorted(samples.items()):
        assert len(runs) == 12
        for key, col in zip(names, zip(*runs), strict=True):
            q1, _, q3 = quantiles(col, method="inclusive")
            table.append([4096 * step, kind, key, *(round(x, 3) for x in (median(col), q1, q3)), len(col)])
    return table


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 3:
        sys.exit("repeat_stride.py STRIDE_BUILD NEW_DIRECTORY")
    build, out = map(Path, sys.argv[1:])
    measure(build, out)
    with (out / "repeat_stride_summary.csv").open("x", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(summarize(out / "repeat_stride.csv"))
