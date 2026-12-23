"""Measure fragmentation and copying. Do not use these builds for timing."""
import csv
from pathlib import Path
import subprocess
import sys

from review_stable import HERE, MODES
from review_g14 import SLOTS


def instrument(root, out):
    out.mkdir()
    for f in root.glob("xbuffer*.hpp"):
        body = f.read_text(encoding="utf8")
        if f.name == "xbuffer_arena.hpp":
            for match, extra in [
                ("buffer_.swap(next);", "++::replacements; if (copy) ::replacement_bytes += used_end_clamped();"),
                ("if (!buffer_.overwrite_in_place(image, size)) return false;", "++::layouts; ::layout_bytes += size;"),
            ]:
                assert body.count(match) == 1
                body = body.replace(match, match + "\n            " + extra)
        (out / f.name).write_bytes(body.encode())


def run(d, roots):
    d.mkdir()
    with (d / "pressure.csv").open("w", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        cols = ("tag stable mode bounded skew exhausted count payload grows open_increases moves whole_bytes epochs "
                "local local_bytes used free logical accessible reserved layouts layout_bytes").split()
        writer.writerow(cols)
        for tag, root in zip(SLOTS, roots, strict=True):
            instrument(root, d / tag)
            for stable in ([False] if tag == "main" else [False, True]):
                for m in MODES:
                    stem = f"probe_{tag}_{m}_{int(stable)}"
                    flags = ["/EHsc"] if m == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
                    if stable:
                        flags.append("/DTEST_STABLE=1")
                    subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                                    "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + tag,
                                    "/Fo:" + stem + ".obj", "/Fe:" + stem + ".exe", HERE / "pressure_g14.cpp"],
                                   cwd=d, check=True)
                    data = subprocess.check_output([d / (stem + ".exe")], text=True)
                    rows = list(csv.reader(data.splitlines()))
                    assert sum(r[2] == "1" for r in rows) == 2
                    assert sum(r[3] == "8192" for r in rows) == 2
                    for r in rows:
                        assert len(r) == len(cols) - 3
                        writer.writerow([tag, int(stable), m, *r])


if __name__ == "__main__":
    if sys.argv[1:2] == ["--g15"]:
        SLOTS = ("main", "g14", "g15")
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g16"]:
        SLOTS = ("main", "g15", "g16")
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g17"]:
        SLOTS = ("g15", "g16", "g17")
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g18"]:
        SLOTS = ("g16", "g17", "g18")
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g19"]:
        SLOTS = ("g17", "g18", "g19")
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g20"]:
        SLOTS = ("g18", "g19", "g20")
        del sys.argv[1]
    elif sys.argv[1:2] == ["--g21"]:
        SLOTS = ("g19", "g20", "g21")
        del sys.argv[1]
    if not __debug__ or len(sys.argv) != 5:
        sys.exit("usage: python pressure.py [--g15..--g21] NEW_DIRECTORY BASE PREVIOUS CANDIDATE")
    run(Path(sys.argv[1]).resolve(), [Path(p) for p in sys.argv[2:]])
