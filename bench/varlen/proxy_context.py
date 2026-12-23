"""G21. Vary preceding work in one MSVC executable without moving the proxy loop."""
import csv
from pathlib import Path
from statistics import median
import subprocess
import sys

import compare
from nested_proxy import loop
from review_stable import HERE, PADS, digest

TAGS = ("g19", "g20")
CONTEXTS = ("first", "other", "full", "nested")
MS = 6


def schedule():
    for turn in range(6):
        for index in range(4):
            pad = PADS[(index + turn) % 4]
            for shift in range(4):
                mode = (shift + turn + index) % 4
                for tag in TAGS if (turn + mode + PADS.index(pad)) % 2 else TAGS[::-1]:
                    yield turn, pad, mode, tag


def build(out, pads, roots):
    out.mkdir()
    source = (HERE / "varlen.cpp").read_text(encoding="utf8")
    # Same measurement site and header instantiations for all four preambles.
    source = source.replace("static void common() {", "static void common(int mode) {")
    source = source.replace("    common();", "    common(std::atoi(argv[2]));")
    start = source.index('    measure("create_inline"')
    end = source.index('    measure("hot_proxy"')
    block = []
    for line in source[start:end].splitlines():
        assert line.startswith("    measure(")
        guard = "mode >= 2" if "return nested(" in line else "mode == 1 || mode == 2"
        block.append("    if (" + guard + ") " + line.strip())
    source = source[:start] + "\n".join(block) + "\n" + source[end:]
    (out / "context.cpp").write_text("#define XBUFFER_BENCH_COMMON\n" + source, encoding="utf8")
    for tag, root in zip(TAGS, roots, strict=True):
        obj = tag + ".obj"
        subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                        "/bigobj", "/O2", "/MT", "/DNDEBUG", "/EHsc", "/I" + str(root.resolve()),
                        "/Fo:" + obj, "context.cpp"], cwd=out, check=True)
        for pad in PADS:
            exe = f"{tag}_{pad}.exe"
            extra = ["/INCLUDE:pad", str(pads / f"pad{pad}.obj")] if pad else []
            subprocess.run(["link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra, obj],
                           cwd=out, check=True)


def measure(build_dir, out):
    compare.pin(6)
    with out.open("x", newline="") as stream:
        w = csv.writer(stream, lineterminator="\n")
        w.writerow("turn pad context tag image start bytes loop before elapsed reps batch check".split())
        for turn, pad, mode, tag in schedule():
            exe = build_dir / f"{tag}_{pad}.exe"
            lines = subprocess.check_output([exe, str(MS), str(mode)], text=True).splitlines()
            assert lines[0] == "no_exceptions 0"
            data = lines[-2].split()
            assert data[:2] == ["time", "hot_proxy"]
            w.writerow([turn, pad, CONTEXTS[mode], tag, digest(exe), *loop(exe), len(lines) - 3, *data[3:]])
            stream.flush()


def check(file):
    samples, images, loops = {}, {}, {}
    with file.open() as f:
        for row, (turn, pad, mode, tag) in zip(csv.DictReader(f), schedule(), strict=True):
            assert [row[k] for k in ("turn", "pad", "context", "tag")] == [str(turn), str(pad), CONTEXTS[mode], tag]
            assert images.setdefault((pad, tag), row["image"]) == row["image"]
            shape = row["start"], row["bytes"], row["loop"]
            assert loops.setdefault(pad, shape) == shape
            assert int(row["before"]) == (0, 10, 19, 9)[mode]
            ns, reps, batch, gold = (int(row[k]) for k in ("elapsed", "reps", "batch", "check"))
            assert ns >= MS * 1000000 and reps > 0 and batch == 8192 and gold == 33558528
            samples.setdefault((mode, turn, pad), {})[tag] = ns / reps / batch
    for mode, name in enumerate(CONTEXTS):
        data = [v for k, v in samples.items() if k[0] == mode]
        ratios = [100 * (v["g20"] / v["g19"] - 1) for v in data]
        print(name, *(round(median(v[t] for v in data), 4) for t in TAGS),
              round(median(ratios), 3), sum(r > 0 for r in ratios), len(ratios))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 6):
        sys.exit("usage: proxy_context.py OUT.csv [BUILD PADS G19 G20]")
    file = Path(sys.argv[1])
    if len(sys.argv) == 6:
        directory = Path(sys.argv[2]).resolve()
        build(directory, Path(sys.argv[3]).resolve(), map(Path, sys.argv[4:]))
        measure(directory, file)
    check(file)
