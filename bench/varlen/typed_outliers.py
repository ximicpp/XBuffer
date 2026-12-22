"""Win64. Measure late increases of the maximum, including reacquisition of proxies."""
import csv
from pathlib import Path
from statistics import median
import subprocess
import sys

from compare import pin
from review_stable import HERE, MODES

PERIODS = (0, 1000, 100, 10, 1)
TAGS = ("prior", "small")


def prepare(build, roots):
    build.mkdir()
    for tag, root in zip(TAGS, roots, strict=True):
        for mode in MODES:
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0",
                                                   "/DXBUFFER_NO_EXCEPTIONS=1"]
            if tag == "small":
                flags.append("/DTYPED_SMALL")
            stem = tag + "_" + mode
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + str(root.resolve()),
                            "/Fo:" + stem + ".obj", "/Fe:" + stem + ".exe", HERE / "typed_outliers.cpp"],
                           cwd=build, check=True)


def plan():
    for t in range(7):
        for period in PERIODS if t % 2 else PERIODS[::-1]:
            for mode in MODES if t % 2 else MODES[::-1]:
                for tag in TAGS if (t + (mode == "on")) % 2 else TAGS[::-1]:
                    yield t, period, mode, tag, int(t == 6)


def measure(build, out):
    pin(6)
    out.mkdir()
    with (out / "outliers.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn period mode tag observe wave n large raised total_ns live_bytes".split())
        for key in plan():
            _, period, mode, tag, observe = key
            data = subprocess.check_output([build / (tag + "_" + mode + ".exe"), str(period), str(observe)], text=True)
            for row in csv.reader(data.splitlines()):
                w.writerow([*key, *row])
    check(out, True)


def check(out, save=False):
    values = {}
    with (out / "outliers.csv").open(newline="") as f:
        it = csv.DictReader(f)
        for key in plan():
            t, period, mode, tag, observe = key
            count = (16383 // period + 1) if period else 0
            for wave in range(3):
                row = next(it)
                assert list(row.values())[:8] == list(map(str, [*key, wave, 16384, count]))
                assert int(row["raised"]) == (count if tag == "small" else 0)
                value = int(row["live_bytes"]) / 1048576 if observe else int(row["total_ns"]) / 16384
                assert value > 0
                values[period, mode, tag, t, wave] = value
        assert next(it, None) is None
    table = ["period wave ref_ns small_ns paired_pct wins ref_mib small_mib".split()]
    for period in PERIODS:
        for wave in range(3):
            x, y = [[values[period, m, tag, t, wave] for m in MODES for t in range(6)] for tag in TAGS]
            memory = [median(values[period, m, tag, 6, wave] for m in MODES) for tag in TAGS]
            changes = [100 * (b / a - 1) for a, b in zip(x, y)]
            table.append([period, wave, round(median(x), 3), round(median(y), 3), round(median(changes), 3),
                          sum(c < 0 for c in changes), *(round(v, 3) for v in memory)])
    path = out / "outlier_summary.csv"
    if save:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 3, 4):
        sys.exit("usage: typed_outliers.py BUILD G16 G17 | BUILD DATA | DATA")
    paths = list(map(Path, sys.argv[1:]))
    if len(paths) == 3:
        prepare(paths[0], paths[1:])
    elif len(paths) == 2:
        measure(*paths)
    else:
        check(paths[0])
