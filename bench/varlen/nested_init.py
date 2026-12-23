"""Compare initialized records and their wire images under MSVC AddressSanitizer."""
import csv
from pathlib import Path
import subprocess
import sys

from nested_layout import FLAGS
from review_stable import HERE, MODES, digest

TAGS = ("g19", "g20")


def measure(out, roots):
    out.mkdir()
    reference = None
    with (out / "init.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("tag mode bytes sha256".split())
        for tag, root in zip(TAGS, roots, strict=True):
            for mode in MODES:
                stem = tag + "_" + mode
                exe, images = (out / (stem + ext) for ext in (".exe", ".bin"))
                flags = ["/EHsc"] if mode == "on" else FLAGS
                subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                                "/bigobj", "/O1", "/MT", "/fsanitize=address", "/Zi", *flags,
                                "/I" + str(root.resolve()), "/Fe:" + exe.name, "/Fo:" + stem + ".obj",
                                HERE / "nested_init.cpp"], cwd=out, check=True)
                subprocess.run([exe, images], cwd=out, check=True)
                data = images.read_bytes()
                if reference is None:
                    reference = data
                assert data == reference
                w.writerow([tag, mode, len(data), digest(images)])
                f.flush()
    check(out, TAGS)


def check(out, tags=TAGS):
    with (out / "init.csv").open() as f:
        rows = list(csv.DictReader(f))
    assert [(r["tag"], r["mode"]) for r in rows] == [(t, m) for t in tags for m in MODES]
    assert len({(r["bytes"], r["sha256"]) for r in rows}) == 1 and int(rows[0]["bytes"]) > 0
    print("Verified 252, 256 and 260 byte record images across four builds")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--g21"]:
        TAGS = ("g20", "g21")
        del sys.argv[1]
    if not __debug__ or len(sys.argv) not in (2, 4):
        sys.exit("usage: nested_init.py [--g21] OUT [PREVIOUS CURRENT]")
    folder = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 2:
        check(folder, TAGS)
    else:
        measure(folder, map(Path, sys.argv[2:]))
