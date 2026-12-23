"""Rerun default-owner images in adjacent G20/G21 pairs without the other capacity controls."""
import csv
import json
from pathlib import Path
import random
from statistics import median
import subprocess
import sys

from compare import pin
from typed_density import SIZES, MODES, PADS, digest


def schedule():
    blocks = [(n, m, p) for n in SIZES for m in MODES for p in PADS]
    for turn in range(4):
        random.Random(21700 + turn).shuffle(blocks)
        for n, mode, pad in blocks:
            tags = ("prior", "default")
            for tag in reversed(tags) if (turn + PADS.index(pad)) % 2 else tags:
                yield turn, n, mode, pad, tag


def measure(build, output):
    pin(6)
    with output.open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn n mode pad tag image wave create destroy full used".split())
        for key in schedule():
            turn, n, mode, pad, tag = key
            exe = build / f"mass_{tag}_{mode}_{pad}.exe"
            rows = list(csv.reader(subprocess.check_output([exe, str(n), "0", "3", "0"], text=True).splitlines()))
            assert rows[0][-1] == str(int(mode == "off")) and rows[-1][0] == "trim"
            h = digest(exe)
            for j in range(3):
                work, times = rows[1 + j * 2:3 + j * 2]
                assert work[:2] == ["work", str(j)] and times[:2] == ["time", str(j)]
                w.writerow([*key, h, j, times[2], times[3], work[3], times[6]])
            f.flush()


def check(output, manifest):
    pairs = {}
    with output.open() as f:
        rows = csv.DictReader(f)
        for t, n, mode, pad, tag in schedule():
            h = manifest["images"][f"mass_{tag}_{mode}_{pad}.exe"][0]
            for j in range(3):
                r = next(rows)
                assert list(r.values())[:7] == list(map(str, (t, n, mode, pad, tag, h, j)))
                c, d, full = (float(r[k]) for k in ("create", "destroy", "full"))
                assert int(r["used"]) == n * 72 and min(c, d) > 0 and c + d < full
                pairs.setdefault((n, j, t, mode, pad), {})[tag] = c + d, full
        assert next(rows, None) is None
    for n in SIZES:
        for j in (0, 2):
            group = [v for k, v in pairs.items() if k[:2] == (n, j)]
            assert len(group) == 32
            print(n, j, "adjacent pair / full %",
                  *(round(median(100 * (v["default"][i] / v["prior"][i] - 1) for v in group), 3) for i in (0, 1)))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 3:
        sys.exit("usage: proxy_pair.py TYPED_BUILD OUTPUT.csv")
    build, path = (Path(p).resolve() for p in sys.argv[1:])
    measure(build, path)
    check(path, json.loads((build / "manifest.json").read_text()))
