"""Paired recheck of the exception-enabled hot_proxy control on the G20 MSVC binaries."""
import csv
import hashlib
import json
from pathlib import Path
from statistics import median
import subprocess
import sys

import compare
from nested_layout import positions
from nested_shape import code
from review_stable import digest, HERE, PADS

TAGS = ("g19", "g20")
MS = 12


def order():
    for turn in range(10):
        for i in range(len(PADS)):
            pad = PADS[(turn + i) % len(PADS)]
            for tag in (TAGS if (turn + PADS.index(pad)) % 2 else TAGS[::-1]):
                yield turn, pad, tag, f"default_common_{tag}_on_{pad}.exe"


def loop(exe):
    import pefile
    pos = positions(exe.with_suffix(".exe.map"))
    begin, = (v for k, v in pos.items() if k.startswith("??$warm@$00@@"))
    with pefile.PE(str(exe), fast_load=True) as image:
        text, = (s.get_data() for s in image.sections if s.Name.rstrip(b"\0") == b".text")
    # The loop starts with lea eax,[rdi+1] and ends with inc / cmp / jl back to it.
    back = text.index(bytes.fromhex("ff c7 3b fe 0f 8c"), begin, begin + 1472)
    end = back + 10
    start = end + int.from_bytes(text[back + 6:end], "little", signed=True)
    assert begin <= start < back and text[start:start + 3] == bytes.fromhex("8d 47 01")
    return start, end - start, hashlib.sha256(text[start:end]).hexdigest()


def isolate(build, out, roots):
    build.mkdir()
    source = (HERE / "varlen.cpp").read_text(encoding="utf8")
    assert source.count("    common();") == 1
    source = source.replace("    common();", '    measure("hot_proxy", 8192, warm<1>);')
    (build / "only.cpp").write_text("#define XBUFFER_BENCH_COMMON\n" + source, encoding="utf8")
    images, headers = {}, {}
    for tag, root in zip(TAGS, roots, strict=True):
        headers[tag] = {p.name: digest(p) for p in root.glob("xbuffer*.hpp")}
        obj = tag + ".obj"
        subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                        "/bigobj", "/O2", "/MT", "/DNDEBUG", "/EHsc", "/I" + str(root.resolve()),
                        "/Fo:" + obj, "only.cpp"], cwd=build, check=True)
        for pad in PADS:
            exe = f"default_common_{tag}_on_{pad}.exe"
            extra = ["/INCLUDE:pad", f"../images/pad{pad}.obj"] if pad else []
            subprocess.run(["link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra, obj],
                           cwd=build, check=True)
            images[exe] = [digest(build / exe), code(build / exe)]
    manifest = {"headers": headers, "images": images}
    with out.with_suffix(".json").open("x") as stream:
        print(json.dumps(manifest, indent=2), file=stream)
    measure(build, out)
    check(out, manifest, True)


def measure(build, out):
    compare.pin(6)
    with out.open("x", newline="") as stream:
        w = csv.writer(stream, lineterminator="\n")
        w.writerow("turn pad tag name image start length loop elapsed reps batch check".split())
        for turn, pad, tag, name in order():
            exe = build / name
            data = compare.run(exe, MS)
            assert not data["no_exceptions"]
            shape = loop(exe)
            w.writerow([turn, pad, tag, name, digest(exe), *shape, *data["timings"]["hot_proxy"]])


def check(path, manifest, alone=False, whole_text=False):
    values, loops, checks = {}, {}, set()
    with path.open() as stream:
        for r, (turn, pad, tag, name) in zip(csv.DictReader(stream), order(), strict=True):
            assert (int(r["turn"]), int(r["pad"]), r["tag"], r["name"]) == (turn, pad, tag, name)
            assert r["image"] == manifest["images"][name][0]
            shape = int(r["start"]), int(r["length"]), r["loop"]
            if whole_text:
                # The pilot recorded the full PE section, including code outside the loop.
                assert shape == (0, 0, manifest["images"][name][1])
            else:
                assert shape[1] == 219 and len(bytes.fromhex(shape[2])) == 32
                assert loops.setdefault(pad, shape) == shape
            ns, reps, batch = (int(r[k]) for k in ("elapsed", "reps", "batch"))
            assert ns >= MS * 1000000 and reps > 0 and batch == 8192
            checks.add(r["check"])
            values.setdefault((turn, pad), {})[tag] = ns / reps / batch
    assert len(checks) == 1 and len(values) == 40
    ratios = [100 * (v["g20"] / v["g19"] - 1) for v in values.values()]
    print("hot_proxy on,", "alone" if alone else "common", "paired % and wins",
          round(median(ratios), 3), sum(v < 0 for v in ratios), len(ratios))


if __name__ == "__main__":
    if __debug__ and len(sys.argv) == 6 and sys.argv[1] == "--alone":
        out = Path(sys.argv[3])
        isolate(Path(sys.argv[2]).resolve() / out.stem, out, map(Path, sys.argv[4:]))
        sys.exit(0)
    if not __debug__ or len(sys.argv) != 3:
        sys.exit("usage: nested_proxy.py IMAGES OUT.csv | --alone BUILD_ROOT OUT.csv G19 G20")
    build, out = map(Path, sys.argv[1:])
    measure(build, out)
    check(out, json.loads((build / "manifest.json").read_text()))
