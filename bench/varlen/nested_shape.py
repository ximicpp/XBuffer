"""Verify unpadded and unchanged code sections. Requires pefile for collection only."""
import csv
import hashlib
from pathlib import Path
import re
import sys

from nested_trace import TAGS
from review_stable import MODES, PADS, digest


def code(path):
    import pefile
    with pefile.PE(str(path), fast_load=True) as image:
        section, = [s for s in image.sections if s.Name.rstrip(b"\0") == b".text"]
        return hashlib.sha256(section.get_data()).hexdigest()


def listing(path):
    lines = path.read_text(errors="replace").splitlines()
    i, j = [n for n, text in enumerate(lines) if text.startswith("?nested@@")]
    # Ignore auto-numbered MSVC labels and comments. Retain opcodes,
    # register allocation, numeric operands and the named call targets.
    return [re.sub(r"\$([A-Za-z_]+)\d+\b", r"$\1", line.split(";")[0].strip())
            for line in lines[i:j] if line.startswith("\t") and line.split(";")[0].strip()]


def pairs(suite):
    if suite == "independent":
        for kind in ("ordinary", "integers"):
            for mode in MODES:
                for pad in PADS:
                    yield [f"default_{kind}_{tag}_{mode}_{pad}.exe" for tag in ("g17", "g18")]
        return
    for a, b in (("prior", "default"), ("bound960", "small"), ("bound4032", "page")):
        for mode in MODES:
            for kind in ("mass", "host"):
                for pad in (PADS if kind == "mass" else (0,)):
                    yield [f"{kind}_{tag}_{mode}_{pad}.exe" for tag in (a, b)]


def collect(out, layout, ordinary, population):
    out.mkdir()
    with (out / "shape.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("tag lines calls jumps normalized reference ordinary image".split())
        for tag in TAGS:
            instructions = listing(layout / tag / "ref.asm")
            exe = ordinary / f"default_common_{tag}_off_0.exe"
            w.writerow([tag, len(instructions), sum(s.startswith("call") for s in instructions),
                        sum(s.startswith("j") for s in instructions),
                        hashlib.sha256("\n".join(instructions).encode()).hexdigest(),
                        code(layout / tag / "-1.exe"), code(exe), digest(exe)])
    for suite, build in (("population", population), ("independent", ordinary)):
        with (out / (suite + ".csv")).open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow("old current old_text current_text old_image current_image".split())
            for a, b in pairs(suite):
                w.writerow([a, b, code(build / a), code(build / b), digest(build / a), digest(build / b)])


def check(out, ordinary, population):
    with (out / "shape.csv").open() as f:
        shapes = list(csv.DictReader(f))
    for tag, r in zip(TAGS, shapes, strict=True):
        assert tag == r["tag"] and r["reference"] == r["ordinary"]
        assert r["image"] == ordinary["images"][f"default_common_{tag}_off_0.exe"][0]
    assert shapes[0]["normalized"] == shapes[1]["normalized"]
    for suite, manifest in (("population", population), ("independent", ordinary)):
        with (out / (suite + ".csv")).open() as f:
            for (a, b), r in zip(pairs(suite), csv.DictReader(f), strict=True):
                assert (a, b) == (r["old"], r["current"]) and r["old_text"] == r["current_text"]
                assert [r["old_image"], r["current_image"]] == [manifest["images"][x][0] for x in (a, b)]


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 5:
        sys.exit("usage: nested_shape.py OUT LAYOUT_BUILD COMMON_BUILD POPULATION_BUILD")
    import json

    out, layout, ordinary, population = map(Path, sys.argv[1:])
    collect(out, layout, ordinary, population)
    check(out, json.loads((ordinary / "manifest.json").read_text()),
          json.loads((population / "manifest.json").read_text()))
