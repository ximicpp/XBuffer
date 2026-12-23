"""Hold the two-proxy integer loop's function start fixed across builds at 33 addresses."""
import csv
import json
from pathlib import Path
from statistics import median
import subprocess
import sys

import compare
import nested_layout as layout
from nested_shape import code
from review_stable import HERE, digest

TAGS = ("g20", "g21")
POINTS = layout.FINE
TURNS, MS, SEED = 6, 6, 21601
PADS = ("alternatd", "alternatf")
LEAD = 336


def build(out, images, roots):
    out.mkdir()
    with (out / "positions.csv").open("x", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow("tag offset start symbols object image text original".split())
        for tag, root in zip(TAGS, roots, strict=True):
            folder = out / tag
            folder.mkdir()
            baseline = images / f"default_integers_{tag}_on_0.exe"
            source = '#include "integers.cpp"\n#include <intrin.h>\n'
            for index, name in enumerate(PADS):
                for n in POINTS[2:]:
                    source += f"__declspec(noinline) void {name}{n}() {{\n" + "__nop();\n" * (n - 4 - index) + "}\n"
            source += "__declspec(noinline) void alternatdLead() {\n" + "__nop();\n" * (LEAD - 7) + "}\n"
            (folder / "probe.cpp").write_text(source)
            subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", "/EHsc", "/I" + str(root), "/I" + str(HERE),
                            "/Fo:ref.obj", "probe.cpp"], cwd=folder, check=True)
            for n in POINTS:
                parts = list(zip(PADS, (n, layout.GAP - n))) if n >= 0 else []
                if tag == TAGS[0] and n >= 0:
                    parts.append((PADS[0], "Lead"))
                layout.link(folder, str(n), parts)
                pos = layout.positions(folder / f"{n}.map", tuple("?" + s for s in PADS))
                symbol, = (s for s in pos if s.startswith("?alternate@@"))
                exe = folder / f"{n}.exe"
                if n == -1:
                    assert code(exe) == code(baseline)
                elif n == 0:
                    reference = pos
                else:
                    assert pos.keys() == reference.keys()
                    assert {k: v - reference[k] for k, v in pos.items() if v != reference[k]} == {symbol: n}
                writer.writerow([tag, n, pos[symbol], len(pos), digest(folder / "ref.obj"), digest(exe),
                                 code(exe), digest(baseline)])


def run(out):
    compare.pin(6)
    with (out / "samples.csv").open("x", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow("turn offset tag image elapsed reps batch check".split())
        for turn, offset, tag in layout.schedule(TAGS, TURNS, POINTS, SEED):
            exe = out / tag / f"{offset}.exe"
            result = compare.run(exe, MS)
            assert not result["no_exceptions"] and len(result["timings"]) == 5
            writer.writerow([turn, offset, tag, digest(exe), *result["timings"]["alternate"]])


def check(out, manifest):
    meta = {}
    with (out / "positions.csv").open() as f:
        rows = csv.DictReader(f)
        for tag in TAGS:
            for n in POINTS:
                r = next(rows)
                assert r["tag"] == tag and int(r["offset"]) == n
                assert r["original"] == manifest["images"][f"default_integers_{tag}_on_0.exe"][0]
                if n == -1:
                    ref = r
                else:
                    assert r["object"] == ref["object"] and r["symbols"] == ref["symbols"]
                    assert int(r["start"]) == int(ref["start"]) + n + (LEAD if tag == TAGS[0] else 0)
                    if tag == TAGS[1]:
                        assert r["start"] == meta[TAGS[0], n]["start"]
                meta[tag, n] = r
        assert next(rows, None) is None
    times = {}
    with (out / "samples.csv").open() as f:
        rows = csv.reader(f)
        next(rows)
        for t, n, tag in layout.schedule(TAGS, TURNS, POINTS, SEED):
            r = next(rows)
            assert r[:4] == [str(t), str(n), tag, meta[tag, n]["image"]]
            elapsed, reps, batch, gold = map(int, r[4:])
            assert elapsed >= MS * 1000000 and reps > 0 and batch == 8 and gold == batch * (2046 + 2047)
            times.setdefault((tag, n), []).append(elapsed / reps / batch)
        assert next(rows, None) is None
    pct = []
    for n in POINTS:
        a, b = [median(times[tag, n]) for tag in TAGS]
        pct.append(100 * (b / a - 1))
    print("alternate, native %", round(pct[0], 2), "matched min / median / max %, faster sites",
          *(round(x, 2) for x in (min(pct[1:]), median(pct[1:]), max(pct[1:]))), sum(x < 0 for x in pct[1:]))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 5:
        sys.exit("usage: proxy_alternate.py OUT IMAGES G20_ROOT G21_ROOT")
    target, images, *roots = (Path(p).resolve() for p in sys.argv[1:])
    build(target, images, roots)
    run(target)
    check(target, json.loads((images / "manifest.json").read_text()))
