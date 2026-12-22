"""Relink host_storage objects with the four MSVC code placements from review_g14."""
import argparse
import csv
from itertools import product
import json
from pathlib import Path
import re
from statistics import median
import subprocess

from host_storage import MODES, N, RAW, TAGS, digest, pin
from review_stable import PADS

FIELDS = ["pad", "offset", *RAW]
SUMMARY = "mode pad phase baseline ref_ns after_ns paired_pct wins pairs".split()


def name(tag, mode, pad):
    return f"{tag}_{mode}_{pad}.exe"


def link(out, objects, pads):
    out.mkdir()
    images = {}
    for tag, mode in product(TAGS, MODES):
        obj = (objects / f"{tag}_{mode}.obj").resolve()
        positions = set()
        for pad in PADS:
            exe = name(tag, mode, pad)
            extra = ["/INCLUDE:pad", (pads / f"pad{pad}.obj").resolve()] if pad else []
            subprocess.run(["link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra, obj],
                           check=True, cwd=out)
            text = (out / (exe + ".map")).read_text(errors="replace")
            offset = int(re.search(r"^ 0001:\w+\s+main\s+([0-9a-fA-F]{16}) f", text, re.M)[1], 16) % 64
            images[exe] = [digest(out / exe), offset]
            positions.add(offset)
        assert len(positions) == len(PADS)
    (out / "manifest.json").write_text(json.dumps(images, indent=2))


def plan():
    for turn in range(4):
        for index, pad in enumerate(PADS):
            for mode in (MODES if (turn + index) % 2 else MODES[::-1]):
                off = int(mode == "off")
                order = TAGS if (off + index) % 2 else TAGS[::-1]
                start = (turn + index) % 4
                for pos, tag in enumerate(order[start:] + order[:start]):
                    yield pad, turn, pos, tag, off, N, 0, 1, 0


def measure(build, out):
    pin(6)
    meta = json.loads((build / "manifest.json").read_text())
    for exe, (sha, _) in meta.items():
        assert sha == digest(build / exe)
    out.mkdir()
    with (out / "host_positions.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(FIELDS)
        for pad, turn, pos, tag, off, *args in plan():
            exe = name(tag, "off" if off else "on", pad)
            lines = subprocess.check_output([build / exe, *map(str, args)], text=True, timeout=60)
            for row in csv.reader(lines.splitlines()):
                w.writerow([pad, meta[exe][1], turn, pos, tag, *row])
            if not pos:
                print(turn, pad, off, flush=True)
                f.flush()


def check(out, save=False):
    data, positions = {}, {}
    with (out / "host_positions.csv").open(newline="") as f:
        it = csv.reader(f)
        assert next(it) == FIELDS
        for pad, *key in plan():
            turn, pos, tag, off, n, limit, reserved, observe = key
            for wave in range(3):
                row = next(it)
                assert int(row[0]) == pad and row[2:11] == list(map(str, [*key, wave]))
                assert 0 <= int(row[1]) < 64
                assert positions.setdefault((tag, off, pad), int(row[1])) == int(row[1])
                obs = {k: int(v) for k, v in zip(FIELDS, row, strict=True) if k != "tag"}
                assert obs["bytes"] == (256 if tag in ("before", "after") else 320)
                assert obs["capacity"] == n and obs["moved"] == 0
                assert min(obs[k] for k in ("create", "write", "destroy")) > 0
                obs["pair"] = obs["create"] + obs["destroy"]
                obs["full"] = obs["pair"] + obs["write"]
                data[tag, off, pad, turn, wave] = obs
        assert next(it, None) is None
    for tag, off in product(TAGS, range(2)):
        assert len({positions[tag, off, p] for p in PADS}) == 4

    summaries = [SUMMARY]
    for mode, pad, baseline in product(MODES, [*PADS, "all"], TAGS[:-1]):
        off = int(mode == "off")
        for phase in ("cold_pair", "create", "destroy", "pair", "full"):
            waves = (0,) if phase == "cold_pair" else (1, 2)
            key = "pair" if phase == "cold_pair" else phase

            def samples(tag):
                return [median(data[tag, off, p, t, i][key] for i in waves) / N
                        for p in PADS if pad in ("all", p) for t in range(4)]

            a, b = samples(baseline), samples("after")
            d = [100 * (y/x - 1) for x, y in zip(a, b, strict=True)]
            summaries.append([mode, pad, phase, baseline, *[round(median(s), 3) for s in (a, b, d)],
                              sum(x < 0 for x in d), len(d)])
    path = out / "host_positions_summary.csv"
    if save:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(summaries)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, x)) for x in summaries]
    print(len(data), "waves and", len(summaries) - 1, "placement comparisons checked")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", type=Path)
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--link", nargs=2, type=Path, metavar=("HOST_OBJECTS", "PADDING_OBJECTS"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    a = p.parse_args()
    if not __debug__:
        p.error("enable assertions")
    if a.link:
        link(a.directory, *a.link)
    elif a.measure:
        measure(a.directory, a.measure)
        check(a.measure, True)
    else:
        check(a.directory)
