"""Relink the MSVC common object. Check loop identity within each shifted pair."""
import csv
from pathlib import Path
import random
from statistics import median
import subprocess
import sys

import compare
import nested_layout
from nested_proxy import loop
from review_stable import digest

STEPS = (0, 16, 32, 48, 64, 96, 128, 192, 256, 272, 320, 384, 448, 512)
VERSIONS = ("g19", "g20")
TURNS = 8
MS = 7


def build(out, images):
    out.mkdir()
    cpp = "#include <intrin.h>\n"
    for n in STEPS[1:]:
        cpp += f"__declspec(noinline) void aaaShim{n}() {{\n" + "__nop();\n" * (n - 4) + "}\n"
    (out / "shim.cpp").write_text(cpp)
    subprocess.run(["cl", "/nologo", "/c", "/MT", "/O2", "/Gy", "shim.cpp"], cwd=out, check=True)
    with (out / "positions.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("tag shift obj image common main measure nested start bytes loop".split())
        for tag in VERSIONS:
            obj = images / f"default_common_{tag}_on.obj"
            for n in STEPS:
                name = f"{tag}_{n}.exe"
                extra = [f"/INCLUDE:?aaaShim{n}@@YAXXZ", "shim.obj"] if n else []
                subprocess.run(["link", "/NOLOGO", "/OUT:" + name, "/MAP:" + name + ".map", *extra, obj],
                               cwd=out, check=True)
                pos = nested_layout.positions(out / (name + ".map"))
                offsets = [next(v for k, v in pos.items() if k.startswith(prefix))
                           for prefix in ("?common@@", "main", "??$measure@P", "?nested@@")]
                w.writerow([tag, n, digest(obj), digest(out / name), *offsets, *loop(out / name)])


def schedule():
    for turn in range(TURNS):
        order = list(STEPS)
        random.Random(21210 + turn).shuffle(order)
        for i, n in enumerate(order):
            for tag in VERSIONS if (i + turn) % 2 else VERSIONS[::-1]:
                yield turn, n, tag


def measure(folder):
    compare.pin(6)
    with (folder / "shift.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn shift tag image elapsed reps batch check".split())
        for turn, n, tag in schedule():
            exe = folder / f"{tag}_{n}.exe"
            result = compare.run(exe, MS)
            assert not result["no_exceptions"] and len(result["timings"]) == 21
            w.writerow([turn, n, tag, digest(exe), *result["timings"]["hot_proxy"]])
            f.flush()


def check(folder):
    with (folder / "positions.csv").open() as f:
        rows = list(csv.DictReader(f))
    images = {}
    for row, (tag, n) in zip(rows, ((v, s) for v in VERSIONS for s in STEPS), strict=True):
        assert row["tag"] == tag and int(row["shift"]) == n
        images[n, tag] = row["image"]
        if not n:
            first = row
        for field in ("common", "main", "nested", "measure", "start"):
            assert int(row[field]) == int(first[field]) + n
        for field in ("bytes", "obj"):
            assert row[field] == first[field]
    for a, b in zip(rows[:len(STEPS)], rows[len(STEPS):], strict=True):
        for field in ("start", "bytes", "measure", "loop"):
            assert a[field] == b[field]
        assert a["obj"] != b["obj"] and a["image"] != b["image"]
    times = {}
    with (folder / "shift.csv").open() as f:
        for row, (turn, n, tag) in zip(csv.DictReader(f), schedule(), strict=True):
            assert [row[k] for k in ("turn", "shift", "tag", "image")] == [str(turn), str(n), tag, images[n, tag]]
            ns, reps, batch, gold = (int(row[k]) for k in ("elapsed", "reps", "batch", "check"))
            assert ns >= MS * 1000000 and reps > 0 and batch == 8192 and gold == 33558528
            times.setdefault((n, tag), []).append(ns / reps / batch)
    for n in STEPS:
        a, b = (times[n, v] for v in VERSIONS)
        print(n, *(round(median(v), 4) for v in (a, b)), round(median(100 * (y / x - 1) for x, y in zip(a, b)), 2))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 3):
        sys.exit("usage: proxy_shift.py DIRECTORY [IMAGES]")
    folder = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 3:
        build(folder, Path(sys.argv[2]).resolve())
        measure(folder)
    check(folder)
