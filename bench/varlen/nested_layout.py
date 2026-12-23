"""MSVC x64. Shift nested() alone or with its helpers by relinking a fixed-size gap."""
import argparse
import csv
from pathlib import Path
import random
import re
from statistics import median
import subprocess

import compare
from review_stable import HERE, digest

CASES = ("append1", "append4", "append16", "default16", "room16", "append200", "reserve2048")
FLAGS = ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
GAP = 512
OFFSETS = (-1, *range(0, GAP + 1, 32))
FINE = (-1, *range(0, GAP + 1, 16))


def positions(path, exclude=("?nestea", "?nesteg")):
    text = path.read_text(errors="replace")
    return {s: int(a, 16) for a, s in re.findall(r"^ 0001:(\w+)\s+(\S+)\s+\w+ f", text, re.M)
            if not s.startswith(exclude)}


def compile_padded(out, root, cpp, offsets, names):
    for index, name in enumerate(names):
        for n in offsets[2:]:
            # Distinct lengths prevent identical COMDAT folding at half the gap.
            count = n - (4 + index)
            cpp += f"__declspec(noinline) void {name}{n}() {{\n" + "__nop();\n" * count + "}\n"
    (out / "relative.cpp").write_text(cpp)
    subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                    "/bigobj", "/O2", "/MT", "/DNDEBUG", *FLAGS, "/I" + str(root.resolve()),
                    "/I" + str(HERE), "/FA", "/Faref.asm", "/Fo:ref.obj", "relative.cpp"], cwd=out, check=True)


def link(out, stem, sections):
    pads = [f"/INCLUDE:?{prefix}{n}@@YAXXZ" for prefix, n in sections if n]
    subprocess.run(["link", "/NOLOGO", "/OPT:REF", "/OUT:" + stem + ".exe",
                    "/MAP:" + stem + ".map", *pads, "ref.obj"], cwd=out, check=True)


def prepare(out, root, offsets=OFFSETS, group=False, lead=0):
    out.mkdir()
    names = ("aaaBlock" if group else "nestea", "nesteg")
    cpp = '#include "common.cpp"\n#include <intrin.h>\n'
    if lead:
        assert not group and lead > 0 and lead % 16 == 0
        # Fixed extra prefix for a second sweep at matched .text offsets.
        cpp += f"__declspec(noinline) void nesteaExtra{lead}() {{\n" + "__nop();\n" * (lead - 7) + "}\n"
    compile_padded(out, root, cpp, offsets, names)
    with (out / "positions.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        header = "offset nested size cache now main symbols moved object image".split()
        w.writerow(header + (["full", "slow"] if group else []))
        for offset in offsets:
            stem = str(offset)
            sections = list(zip(names, (offset, GAP - offset))) if offset >= 0 else []
            if lead and offset >= 0:
                sections.append(("nesteaExtra", lead))
            link(out, stem, sections)
            pos = positions(out / (stem + ".map"), tuple("?" + n for n in names))
            name = next(k for k in pos if k.startswith("?nested@@"))
            start = pos[name]
            if offset == 0:
                fixed = pos
            moved = -1
            if offset >= 0:
                assert fixed.keys() == pos.keys()
                changed = {k: pos[k] - v for k, v in fixed.items() if pos[k] != v}
                if group and offset:
                    if offset == offsets[2]:
                        members = set(changed)
                    assert changed == dict.fromkeys(members, offset)
                else:
                    assert changed == ({name: offset} if offset else {}), list(changed.items())[:4]
                moved = len(changed)
            cache = next(v for k, v in pos.items() if k.startswith("?create_v@StableCache"))
            now = next(v for k, v in pos.items() if k.startswith("?now@steady_clock"))
            helpers = [next(v for k, v in pos.items() if k.startswith(prefix))
                       for prefix in ("?emplace_full@", "?first_block_slow@")] if group else []
            w.writerow([offset, start, now - start - (GAP - offset if offset >= 0 else 0), cache,
                        now, pos["main"], len(pos), moved, digest(out / "ref.obj"), digest(out / (stem + ".exe")),
                        *helpers])


def schedule(tags, turns, offsets=OFFSETS, seed=712):
    for t in range(turns):
        order = list(offsets)
        random.Random(seed + t).shuffle(order)
        for j, offset in enumerate(order):
            for tag in tags if (t + j) % 2 else tags[::-1]:
                yield t, offset, tag


def measure(build, out, tags, turns, ms, offsets=OFFSETS, seed=712):
    compare.pin(6)
    out.mkdir()
    sig = None
    for tag in tags:
        folder = build / tag
        with (folder / "positions.csv").open() as f:
            rows = list(csv.DictReader(f))
        assert [int(r["offset"]) for r in rows] == list(offsets)
        for row in rows:
            assert digest(folder / (row["offset"] + ".exe")) == row["image"]
        (out / (tag + ".csv")).write_bytes((folder / "positions.csv").read_bytes())
    with (out / "samples.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn offset tag case elapsed reps batch check".split())
        for t, offset, tag in schedule(tags, turns, offsets, seed):
            result = compare.run(build / tag / f"{offset}.exe", ms)
            if sig is None:
                sig = compare.signature(result)
            assert sig == compare.signature(result) and sig[0] == 1
            for name in CASES:
                w.writerow([t, offset, tag, name, *result["timings"][name]])
            f.flush()


def check(out, tags, turns, ms, save=False, offsets=OFFSETS, seed=712, group=False, leads=None):
    data, checks = {}, {}
    with (out / "samples.csv").open() as f:
        rows = csv.DictReader(f)
        for t, offset, tag in schedule(tags, turns, offsets, seed):
            for name in CASES:
                row = next(rows)
                assert list(row.values())[:4] == [str(t), str(offset), tag, name]
                elapsed, reps, batch, gold = map(int, list(row.values())[4:])
                assert reps > 0 and batch > 0 and elapsed >= ms * 1000000
                assert checks.setdefault(name, (batch, gold)) == (batch, gold)
                data.setdefault((tag, offset, name), []).append(elapsed / reps / batch)
        assert next(rows, None) is None
    table = [["tag", "offset", *CASES]]
    for tag in tags:
        with (out / (tag + ".csv")).open() as f:
            positions = list(csv.DictReader(f))
        assert [int(r["offset"]) for r in positions] == list(offsets)
        assert ("full" in positions[0]) == group
        for name in ("object", "size", "symbols"):
            assert len({r[name] for r in positions}) == 1
        lead = (leads or {}).get(tag, 0)
        moving = int(positions[2]["moved"]) if group else 1
        if group:
            assert 4 <= moving < int(positions[0]["symbols"])
        for row, offset in zip(positions, offsets):
            assert int(row["nested"]) == int(positions[0]["nested"]) + (offset + lead if offset >= 0 else 0)
            assert int(row["moved"]) == (-1 if offset < 0 else moving * int(offset > 0))
            for k in (("cache", "full", "slow") if group else ("cache",)):
                assert int(row[k]) == int(positions[0][k]) + (max(0, offset) if group else 0)
            for k in ("main", "now"):
                assert int(row[k]) == int(positions[0][k]) + (GAP + lead if offset >= 0 else 0)
            table.append([tag, offset, *[round(median(data[tag, offset, name]), 3) for name in CASES]])
        for name in ("default16", "room16"):
            times = [median(data[tag, n, name]) for n in offsets[1:]]
            print(tag, name, "native / best / median / worst / spread %",
                  *(round(x, 2) for x in (median(data[tag, -1, name]), min(times), median(times),
                                         max(times), 100 * (max(times) / min(times) - 1))))
    path = out / "medians.csv"
    if save:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open() as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    actions = parser.add_mutually_exclusive_group(required=True)
    actions.add_argument("--prepare", type=Path)
    actions.add_argument("--measure", type=Path)
    actions.add_argument("--check", action="store_true")
    parser.add_argument("--tags", nargs="+", default=["g16", "g17", "g18"])
    parser.add_argument("--turns", type=int, default=6)
    parser.add_argument("--ms", type=int, default=8)
    parser.add_argument("--fine", action="store_true", help="Include intermediate 16-byte placements")
    parser.add_argument("--group", action="store_true", help="Shift the caller together with its allocation helpers")
    parser.add_argument("--seed", type=int, default=712)
    args = parser.parse_args()
    if not __debug__ or args.ms < 1 or args.turns < 2:
        parser.error("use positive timing, at least two turns and enable assertions")
    offsets = FINE if args.fine else OFFSETS
    if args.prepare:
        prepare(args.path.resolve(), args.prepare, offsets, args.group)
    else:
        if args.measure:
            measure(args.path.resolve(), args.measure, args.tags, args.turns, args.ms, offsets, args.seed)
        check(args.measure or args.path, args.tags, args.turns, args.ms, bool(args.measure), offsets, args.seed,
              args.group)
