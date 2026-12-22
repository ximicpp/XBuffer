"""Alternate reservation protection in the Win64 4 MiB first-page probe."""
import argparse
import csv
from pathlib import Path
from statistics import median
import subprocess

from review_stable import HERE

HEAD = "turn rw n width mode reserve commit_touch decommit release peak remaining trim".split()
SUMMARY = "width metric noaccess readwrite paired_pct wins pairs".split()


def plan():
    for turn in range(16):
        for width in ((1, 16) if turn % 2 else (16, 1)):
            for rw in ((0, 1) if (turn // 2 + width) % 2 else (1, 0)):
                yield turn, width, rw


def measure(out):
    out.mkdir()
    subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                    "/O2", "/MT", "/EHsc", "/I" + str(HERE.parents[1]), "/Fe:probe.exe",
                    HERE / "vm_groups.cpp"], cwd=out, check=True)
    with (out / "protection.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(HEAD)
        for turn, width, rw in plan():
            args = [out / "probe.exe", "32768", str(width), "2", str(rw)]
            text = subprocess.check_output(args, text=True, timeout=60)
            row, = csv.reader(text.splitlines())
            w.writerow([turn, rw, *row])
            f.flush()


def check(out, save=False):
    samples = {}
    with (out / "protection.csv").open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == HEAD
        for (turn, width, rw), r in zip(plan(), rows, strict=True):
            assert list(map(int, r[:5])) == [turn, rw, 32768, width, 2]
            reserve, activate, retire, release, peak, left, trim = map(float, r[5:])
            assert min(reserve, activate, release) > 0 and retire >= 0
            assert peak >= 128 * 2**20 and left >= (128 * 2**20) // width and trim < left
            total = reserve + activate + retire + release
            samples[turn, width, rw] = reserve, activate, retire + release, total, peak / 2**20
    summary = [SUMMARY]
    for width in (1, 16):
        for i, key in enumerate(("reserve_ns", "commit_touch_ns", "teardown_ns", "total_ns", "private_mib")):
            a, b = [[samples[t, width, rw][i] for t in range(16)] for rw in (0, 1)]
            delta = [100 * (y / x - 1) for x, y in zip(a, b, strict=True)]
            summary.append([width, key, *(round(median(s), 3) for s in (a, b, delta)),
                            sum(v < 0 for v in delta), len(delta)])
    dest = out / "protection_summary.csv"
    if save:
        with dest.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(summary)
    with dest.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, r)) for r in summary]
    print("64 sparse reservations and 10 phase comparisons checked")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", type=Path)
    p.add_argument("--check", action="store_true")
    a = p.parse_args()
    if not __debug__:
        p.error("enable assertions")
    if not a.check:
        measure(a.directory)
    check(a.directory, save=not a.check)
