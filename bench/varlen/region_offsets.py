"""Relink the same saturated-cache workload at four offsets and replay paired changes."""
import argparse
import csv
import json
from pathlib import Path
import random
import re
from statistics import median
import subprocess

from region_reuse import CASES, TAGS, MODES, FIELDS, SUMMARY, metrics, trial, pin, digest
from review_stable import PADS

CASE = CASES[1]
KEY = "turn mode pad tag main_mod64"


def prepare(work, builds):
    for tag, folder in zip(TAGS, builds, strict=True):
        sha = json.loads((folder / "manifest.json").read_text())
        for mode in MODES:
            base = f"after_{mode}"
            assert sha[base] == digest(folder / (base + ".exe"))
            starts = set()
            for pad in PADS:
                name = f"{tag}_{mode}_{pad}"
                extra = ["/INCLUDE:pad", f"pad{pad}.obj"] if pad else []
                subprocess.run(["link", "/NOLOGO", "/OUT:" + name + ".exe", "/MAP:" + name + ".map",
                                *extra, folder / (base + ".obj")], cwd=work, check=True)
                text = (work / (name + ".map")).read_text(errors="replace")
                addr = int(re.search(r"^ 0001:\w+\s+main\s+([0-9a-fA-F]{16}) f", text, re.M)[1], 16) % 64
                starts.add(addr)
                yield (tag, mode, pad), (work / (name + ".exe"), addr)
            assert len(starts) == len(PADS)


def order():
    for turn in range(4):
        jobs = [(mode, pad) for mode in MODES for pad in PADS]
        random.Random(642 + turn).shuffle(jobs)
        for mode, pad in jobs:
            for tag in TAGS if (turn + (mode == "on")) % 2 == 0 else TAGS[::-1]:
                yield turn, mode, pad, tag


def measure(work, before, after, pads):
    work.mkdir()
    for p in PADS[1:]:
        obj = f"pad{p}.obj"
        (work / obj).write_bytes((pads / obj).read_bytes())
    images = dict(prepare(work, [before.resolve(), after.resolve()]))
    pin(6)
    with (work / "region_offsets.csv").open("x", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow((KEY + " " + FIELDS).split())
        for turn, mode, pad, tag in order():
            exe, start = images[tag, mode, pad]
            rows = trial(exe, CASE)
            metrics(rows, CASE, mode)
            for r in rows:
                writer.writerow([turn, mode, pad, tag, start, *r.values()])
            f.flush()
            print(turn, mode, pad, tag, flush=True)
    check(work, write=True)


def check(work, write=False):
    with (work / "region_offsets.csv").open(newline="") as f:
        rows = list(csv.DictReader(f))
    index = 0
    data, positions = {}, {}
    for turn, mode, pad, tag in order():
        group = rows[index:index + CASE[1]]
        index += CASE[1]
        start = int(group[0]["main_mod64"])
        assert 0 <= start < 64 and positions.setdefault((tag, mode, pad), start) == start
        for r in group:
            assert [r[k] for k in KEY.split()] == list(map(str, [turn, mode, pad, tag, start]))
        data[tag, mode, pad, turn] = dict(zip(SUMMARY.split(), metrics(group, CASE, mode), strict=True))
    assert len(rows) == index
    table = ["mode pad phase before_ns after_ns paired_pct wins pairs".split()]
    for mode in MODES:
        for tag in TAGS:
            assert len({positions[tag, mode, p] for p in PADS}) == len(PADS)
        for pad in (*PADS, "all"):
            for phase in ("create_ns", "destroy_ns", "trim_ns", "all_ns"):
                values = [[data[t, mode, p, turn][phase] for t in TAGS]
                          for p in PADS if pad in (p, "all") for turn in range(4)]
                ratios = [100 * (b / a - 1) for a, b in values]
                summary = [round(median(x), 3) for x in zip(*values, strict=True)]
                table.append([mode, pad, phase, *summary, round(median(ratios), 3),
                              sum(x < 0 for x in ratios), len(values)])
    path = work / "region_offsets_summary.csv"
    if write:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]
    print(f"Verified {index} cycles and {len(table) - 1} summary rows")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--measure", nargs=3, type=Path, metavar=("OLD_REGION", "NEW_REGION", "PADS"))
    action.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.measure:
        measure(args.path.resolve(), *args.measure)
    else:
        check(args.path.resolve())
