"""Separate nested caller placement, first-block helper placement, capacity and batch size."""
import csv
import hashlib
from pathlib import Path
import random
from statistics import mean, median, pstdev
import subprocess
import sys

import compare
import nested_layout as layout
import nested_shape
from review_stable import HERE, digest

PADS = ("nestea", "nesteg", "first_block_a", "first_block_z")
OFFSETS = layout.OFFSETS[1:]
CASES = [(initial, batch) for initial in (0, 4032, 32768) for batch in (16, 64)]
POINTS = [(x, 0) for x in OFFSETS] + [(0, x) for x in OFFSETS[1:]]
TURNS = 12
MS = 5


def prepare(out, src):
    out.mkdir()
    code = (HERE / "varlen.cpp").read_text(encoding="utf8")
    driver = """
    if (argc == 3) {
        constexpr int initial[] = {0, 4032, 32768};
        const int first = std::atoi(argv[2]);
        for (int k = 0; k < 6; ++k) {
            const int which = (first + k) % 6;
            int reserve = initial[which / 2];
            measure("probe", which % 2 ? 64 : 16, [=](int n) { return nested(n, 16, reserve); });
        }
        return 0;
    }
    common();"""
    assert code.count("    common();") == 1
    code = "#define XBUFFER_BENCH_COMMON\n#include <intrin.h>\n" + code.replace("    common();", driver)
    layout.compile_padded(out, src, code, layout.OFFSETS, PADS)
    body = nested_shape.listing(out / "ref.asm")
    signature = hashlib.sha256("\n".join(body).encode()).hexdigest()
    print("nested", len(body), signature)
    with (out / "points.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("caller helper nested first_block symbols moved body object image".split())
        for caller, helper in POINTS:
            stem = f"{caller}_{helper}"
            layout.link(out, stem, zip(PADS, (caller, layout.GAP - caller, helper, layout.GAP - helper)))
            pos = layout.positions(out / (stem + ".map"), tuple("?" + pad for pad in PADS))
            if not caller and not helper:
                fixed = pos
                nested, first = (next(k for k in pos if k.startswith(x))
                                 for x in ("?nested@@", "?first_block_slow@"))
            assert fixed.keys() == pos.keys()
            moved = {k: pos[k] - v for k, v in fixed.items() if v != pos[k]}
            assert moved == {k: n for k, n in [(nested, caller), (first, helper)] if n}, list(moved.items())[:3]
            w.writerow([caller, helper, pos[nested], pos[first], len(pos), len(moved), signature,
                        digest(out / "ref.obj"), digest(out / (stem + ".exe"))])


def schedule():
    for turn in range(TURNS):
        order = POINTS.copy()
        random.Random(29103 + turn).shuffle(order)
        for caller, helper in order:
            yield turn, caller, helper, (turn + (caller + helper) // 32) % len(CASES)


def measure(build, out):
    compare.pin(6)
    out.mkdir()
    with (build / "points.csv").open() as f:
        for r in csv.DictReader(f):
            assert r["image"] == digest(build / (r["caller"] + "_" + r["helper"] + ".exe"))
    (out / "points.csv").write_bytes((build / "points.csv").read_bytes())
    with (out / "samples.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn caller helper initial batch elapsed reps check".split())
        for turn, caller, helper, start in schedule():
            lines = subprocess.check_output([build / f"{caller}_{helper}.exe", str(MS), str(start)], text=True).splitlines()
            assert len(lines) == 7 and lines[0] == "no_exceptions 1"
            for k, s in enumerate(lines[1:]):
                initial, batch = CASES[(start + k) % len(CASES)]
                labels, fields = s.split()[:2], s.split()[3:]
                assert labels == ["time", "probe"] and int(fields[2]) == batch
                w.writerow([turn, caller, helper, initial, batch, fields[0], fields[1], fields[3]])
            f.flush()
    check(out)


def check(out):
    with (out / "points.csv").open() as f:
        rows = list(csv.DictReader(f))
    assert len({(r["body"], r["object"], r["symbols"]) for r in rows}) == 1
    for r, (c, h) in zip(rows, POINTS, strict=True):
        assert (int(r["caller"]), int(r["helper"])) == (c, h)
        assert int(r["nested"]) - int(rows[0]["nested"]) == c
        assert int(r["first_block"]) - int(rows[0]["first_block"]) == h
        assert int(r["moved"]) == int(c + h > 0)
    data = {}
    with (out / "samples.csv").open() as f:
        samples = csv.DictReader(f)
        for turn, caller, helper, start in schedule():
            for k in range(len(CASES)):
                initial, batch = CASES[(k + start) % len(CASES)]
                t, c, h, i, b, ns, reps, gold = map(int, next(samples).values())
                assert (t, c, h, i, b) == (turn, caller, helper, initial, batch)
                assert ns >= MS * 1000000 and reps > 0
                assert gold == b * (15 + 64 + ord("m")) + b * (b - 1) // 2
                data.setdefault((c, h, i, b), []).append(ns / reps / b)
        assert next(samples, None) is None
    for initial, batch in CASES:
        for name, symbol, points in [("caller", "nested", [(x, 0) for x in OFFSETS]),
                                     ("helper", "first_block", [(0, x) for x in OFFSETS])]:
            v = [median(data[a, b, initial, batch]) for a, b in points]
            residues = {}
            for offset, time in zip(OFFSETS, v, strict=True):
                residues.setdefault((int(rows[0][symbol]) + offset) % 64, []).append(time)
            print(initial, batch, name, "median / range / spread % / SD / means by start mod 64",
                  *(round(x, 2) for x in (median(v), max(v) - min(v), 100 * (max(v) / min(v) - 1), pstdev(v))),
                  {k: round(mean(times), 2) for k, times in sorted(residues.items())})


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 4):
        sys.exit("usage: nested_factor.py RESULTS [BUILD ROOT | --measure BUILD]")
    out = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 2:
        check(out)
    elif sys.argv[2] == "--measure":
        measure(Path(sys.argv[3]).resolve(), out)
    else:
        build, src = map(Path, sys.argv[2:])
        prepare(build.resolve(), src.resolve())
        measure(build.resolve(), out)
