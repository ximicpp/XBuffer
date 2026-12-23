"""Counterfactual G20 links. Restore the three G19 symbol ranges independently, without executing padding."""
import csv
from pathlib import Path
import random
from statistics import median
import subprocess
import sys

import compare
from nested_proxy import loop
from nested_layout import positions, link
from review_stable import HERE, digest

GAPS = (("emz", 64), ("nesteg", 80), ("trb", 128))
LINKS = ("g19", *map(str, range(8)))
MS = 8
TURNS = 14


def build(out, roots):
    out.mkdir()
    cpp = '#include "common.cpp"\n#include <intrin.h>\n'
    for name, n in GAPS:
        cpp += f"__declspec(noinline) void {name}{n}() {{\n" + "__nop();\n" * (n - 4) + "}\n"
    with (out / "positions.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("link obj image symbols moved enable clock tail main start bytes loop".split())
        for t, root in zip(("g19", "g20"), roots, strict=True):
            (out / "relative.cpp").write_text(cpp)
            subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", "/EHsc", "/I" + str(root.resolve()),
                            "/I" + str(HERE), "/Fo:ref.obj", "relative.cpp"], cwd=out, check=True)
            for label in LINKS[:1] if t == "g19" else LINKS[1:]:
                mask = int(label) if label != "g19" else 0
                link(out, label, [p for i, p in enumerate(GAPS) if mask >> i & 1])
                pos = positions(out / (label + ".map"), tuple("?" + n for n, _ in GAPS))
                if t == "g19":
                    ref = pos
                assert pos.keys() == ref.keys()
                moved = sum(v != ref[k] for k, v in pos.items())
                starts = [next(v for k, v in pos.items() if k.startswith(prefix))
                          for prefix in ("?enable_prefix@", "?now@", "?try_expand_block@", "main")]
                exe = out / (label + ".exe")
                (out / (label + ".map")).rename(exe.with_suffix(".exe.map"))
                w.writerow([label, digest(out / "ref.obj"), digest(exe), len(pos), moved, *starts, *loop(exe)])
                f.flush()


def schedule():
    for turn in range(TURNS):
        tags = list(LINKS)
        random.Random(21290 + turn).shuffle(tags)
        for tag in tags:
            yield turn, tag


def measure(out):
    compare.pin(6)
    with (out / "samples.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn link image elapsed reps batch check".split())
        for turn, tag in schedule():
            exe = out / (tag + ".exe")
            data = compare.run(exe, MS)
            assert not data["no_exceptions"] and len(data["timings"]) == 21
            w.writerow([turn, tag, digest(exe), *data["timings"]["hot_proxy"]])
            f.flush()


def check(out):
    with (out / "positions.csv").open() as f:
        rows = list(csv.DictReader(f))
    ref = rows[0]
    images = {}
    for label, r in zip(LINKS, rows, strict=True):
        assert r["link"] == label
        images[label] = r["image"]
        for k in ("symbols", "start", "bytes", "loop"):
            assert ref[k] == r[k]
        if label == "g19":
            continue
        assert r["obj"] == rows[1]["obj"] != ref["obj"]
        delta = 0
        for i, ((_, n), k) in enumerate(zip(GAPS, ("enable", "clock", "tail"), strict=True)):
            if not (int(label) >> i & 1):
                delta += n
            assert int(ref[k]) - int(r[k]) == delta
        assert int(ref["main"]) - int(r["main"]) == delta
        assert (int(r["moved"]) == 0) == (label == "7")
    times = {}
    with (out / "samples.csv").open() as f:
        for (turn, tag), r in zip(schedule(), csv.DictReader(f), strict=True):
            assert (turn, tag, images[tag]) == (int(r["turn"]), r["link"], r["image"])
            ns, reps, batch, gold = (int(r[k]) for k in ("elapsed", "reps", "batch", "check"))
            assert ns >= MS * 1000000 and reps > 0 and batch == 8192 and gold == 33558528
            times.setdefault(tag, []).append(ns / reps / batch)
    for tag in LINKS:
        print(tag, round(median(times[tag]), 4),
              round(median(100 * (x / y - 1) for x, y in zip(times[tag], times["g19"])), 2))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 4):
        sys.exit("usage: proxy_restore.py DIRECTORY [G19 G20]")
    folder = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 4:
        build(folder, map(Path, sys.argv[2:]))
        measure(folder)
    check(folder)
