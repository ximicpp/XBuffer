"""Verify unpadded and unchanged code sections. Requires pefile for collection only."""
import csv
import hashlib
from pathlib import Path
import re
import sys

from nested_trace import CURRENT, G20, G21, TAGS
from review_stable import MODES, PADS, digest


def code(path):
    import pefile
    with pefile.PE(str(path), fast_load=True) as image:
        section, = [s for s in image.sections if s.Name.rstrip(b"\0") == b".text"]
        return hashlib.sha256(section.get_data()).hexdigest()


def listing(path, symbol="?nested@@"):
    lines = path.read_text(errors="replace").splitlines()
    i, j = [n for n, text in enumerate(lines) if text.startswith(symbol)]
    # Ignore auto-numbered MSVC labels and comments. Retain opcodes,
    # register allocation, numeric operands and the named call targets.
    return [re.sub(r"\$([A-Za-z_]+)\d+\b", r"$\1", line.split(";")[0].strip())
            for line in lines[i:j] if line.startswith("\t") and line.split(";")[0].strip()]


def first_block(out, layout):
    # Keep the instructions of the allocation helper for inspection even
    # when the compiler leaves the calling loop unchanged.
    with (out / "first_block.csv").open("x", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow(["tag", "entry", "instruction"])
        for tag in ("g18", "g19"):
            lines = listing(layout / tag / "ref.asm", "?first_block_slow@")
            writer.writerows((tag, i, line) for i, line in enumerate(lines))


def initialization(out, layout):
    # Save only the in-capacity append up to the call on a full vector.
    with (out / "append.csv").open("x", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow(["tag", "entry", "instruction"])
        for tag in G20:
            lines = listing(layout / tag / "ref.asm")
            end, = [i for i, s in enumerate(lines) if s.startswith("call\t?emplace_full@")]
            start = max(i for i in range(end) if lines[i].startswith("jae\t"))
            writer.writerows((tag, i, lines[i]) for i in range(start, end))


def group_shape(out, build):
    """Compare the three unpadded links. Ignore MSVC's temporary serial numbers."""
    import nested_layout

    with out.open("x", newline="") as stream:
        w = csv.writer(stream, lineterminator="\n")
        w.writerow("tag symbols capacity_copy nested full slow lines normalized text".split())
        for tag in ("g19", "fold", "g20"):
            folder = build / tag
            pos = nested_layout.positions(folder / "-1.map")
            body = [re.sub(r"\$\d+", "$", line) for line in listing(folder / "ref.asm")]
            offsets = [next((v for k, v in pos.items() if k.startswith(prefix)), -1)
                       for prefix in ("??0MaximumCapacity@", "?nested@@", "?emplace_full@", "?first_block_slow@")]
            w.writerow([tag, len(pos), *offsets, len(body), hashlib.sha256("\n".join(body).encode()).hexdigest(),
                        code(folder / "-1.exe")])


def pairs(suite, tags=TAGS):
    if suite == "tails":
        for mode in MODES:
            for pad in PADS:
                yield [f"skew_{role}_{mode}_{pad}.exe" for role in ("g9", "next")]
        return
    if suite == "independent":
        for kind in ("ordinary", "integers"):
            for mode in MODES:
                for pad in PADS:
                    yield [f"default_{kind}_{tag}_{mode}_{pad}.exe" for tag in tags[1:]]
        return
    for a, b in (("prior", "default"), ("bound960", "small"), ("bound4032", "page")):
        for mode in MODES:
            for kind in ("mass", "host"):
                for pad in (PADS if kind == "mass" else (0,)):
                    yield [f"{kind}_{tag}_{mode}_{pad}.exe" for tag in (a, b)]


def suites(ordinary, population, tails):
    yield "population", population
    yield "independent", ordinary
    if tails is not None:
        yield "tails", tails


def collect(out, layout, ordinary, population, tags=TAGS, tails=None):
    out.mkdir()
    if tags == CURRENT:
        first_block(out, layout)
    if tags == G20:
        initialization(out, layout)
    with (out / "shape.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("tag lines calls jumps normalized reference ordinary image".split())
        for tag in tags:
            instructions = listing(layout / tag / "ref.asm")
            exe = ordinary / f"default_common_{tag}_off_0.exe"
            w.writerow([tag, len(instructions), sum(s.startswith("call") for s in instructions),
                        sum(s.startswith("j") for s in instructions),
                        hashlib.sha256("\n".join(instructions).encode()).hexdigest(),
                        code(layout / tag / "-1.exe"), code(exe), digest(exe)])
    for suite, build in suites(ordinary, population, tails):
        with (out / (suite + ".csv")).open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow("old current old_text current_text old_image current_image".split())
            for a, b in pairs(suite, tags):
                w.writerow([a, b, code(build / a), code(build / b), digest(build / a), digest(build / b)])


def check(out, ordinary, population, tags=TAGS, tails=None):
    with (out / "shape.csv").open() as f:
        shapes = list(csv.DictReader(f))
    for tag, r in zip(tags, shapes, strict=True):
        assert tag == r["tag"] and r["reference"] == r["ordinary"]
        assert r["image"] == ordinary["images"][f"default_common_{tag}_off_0.exe"][0]
    if tags == TAGS:
        assert shapes[0]["normalized"] == shapes[1]["normalized"]
    for suite, manifest in suites(ordinary, population, tails):
        with (out / (suite + ".csv")).open() as f:
            for (a, b), r in zip(pairs(suite, tags), csv.DictReader(f), strict=True):
                assert (a, b) == (r["old"], r["current"])
                if tags in (TAGS, G20):
                    assert r["old_text"] == r["current_text"]
                assert [r["old_image"], r["current_image"]] == [manifest["images"][x][0] for x in (a, b)]


if __name__ == "__main__":
    if __debug__ and len(sys.argv) == 4 and sys.argv[1] == "--group":
        group_shape(Path(sys.argv[2]), Path(sys.argv[3]))
        sys.exit(0)
    tags = TAGS
    if sys.argv[1:2] == ["--g19"]:
        tags = CURRENT
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g20"]:
        tags = G20
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g21"]:
        tags = G21
        del sys.argv[1]
    if not __debug__ or len(sys.argv) != (6 if tags in (G20, G21) else 5):
        sys.exit("usage: nested_shape.py [--g19|--g20|--g21] OUT LAYOUT_BUILD COMMON_BUILD POPULATION_BUILD "
                 "[TAIL_BUILD for --g20 or --g21]")
    import json

    out, layout, ordinary, population = map(Path, sys.argv[1:5])
    tails = Path(sys.argv[5]) if tags in (G20, G21) else None
    collect(out, layout, ordinary, population, tags, tails)
    check(out, json.loads((ordinary / "manifest.json").read_text()),
          json.loads((population / "manifest.json").read_text()), tags,
          json.loads((tails / "manifest.json").read_text()) if tails else None)
