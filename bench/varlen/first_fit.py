"""Compare public string and vector placement with and without reusable space."""
import csv
from pathlib import Path
import subprocess
import sys

from nested_layout import FLAGS
from review_stable import HERE, MODES, digest


def collect(out, roots):
    out.mkdir()
    reference = None
    with (out / "fit.csv").open("x", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow("tag mode cases bytes sha256".split())
        for tag, root in zip(("g18", "g19"), roots, strict=True):
            for mode in MODES:
                label = tag + "_" + mode
                flags = ["/EHsc"] if mode == "on" else FLAGS
                exe = out / (label + ".exe")
                images = out / (label + ".bin")
                subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                                "/bigobj", "/O1", "/MT", "/fsanitize=address", "/Zi", *flags,
                                "/I" + str(root.resolve()), "/Fe:" + exe.name, "/Fo:" + label + ".obj",
                                HERE / "first_fit.cpp"], cwd=out, check=True)
                result = subprocess.check_output([exe, images], cwd=out, text=True)
                assert result.strip() == "3885 verified"
                if reference is None:
                    reference = images.read_bytes()
                assert reference == images.read_bytes()
                writer.writerow([tag, mode, 3885, len(reference), digest(images)])
    check(out)


def check(out):
    with (out / "fit.csv").open() as f:
        rows = list(csv.DictReader(f))
    assert [(r["tag"], r["mode"]) for r in rows] == [(t, m) for t in ("g18", "g19") for m in MODES]
    assert all(int(r["cases"]) == 3885 and int(r["bytes"]) > 0 for r in rows)
    assert len({(r["sha256"], r["bytes"]) for r in rows}) == 1
    print("3,885 placement images matched across 4 builds")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 4):
        sys.exit("usage: first_fit.py OUT [G18 G19]")
    out = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 2:
        check(out)
    else:
        collect(out, map(Path, sys.argv[2:]))
