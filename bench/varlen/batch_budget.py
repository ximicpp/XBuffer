"""Run checked Win64 ownership and cross-thread descriptor budget sweeps."""
from pathlib import Path
import csv
import subprocess
import sys

from review_stable import HERE, MODES


def check(folder):
    for mode in MODES:
        with (folder / ("budget_" + mode + ".csv")).open(newline="") as f:
            rows = csv.reader(f)
            assert next(rows) == ["threads", "owners", "empty", "bytes"]
            for (threads, n), row in zip([(1, 66000)] + [(8, 8800)] * 4, rows, strict=True):
                count, owners, empty, size = map(int, row)
                assert count == threads and owners == n and 0 < empty <= 512 and size == 2120
                assert count > 1 or empty == 512
    print("10 descriptor budget and worker teardown runs checked")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python batch_budget.py NEW_DIRECTORY")
    folder = Path(sys.argv[1]).resolve()
    folder.mkdir()
    for mode in MODES:
        flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
        exe = folder / (mode + ".exe")
        subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/permissive-", "/Zc:preprocessor",
                        "/bigobj", "/O1", "/MT", "/Zi", "/fsanitize=address", *flags, "/I" + str(HERE.parent.parent),
                        "/Fo:" + mode + ".obj", "/Fe:" + exe.name, HERE / "batch_budget.cpp"],
                       cwd=folder, check=True)
        data = subprocess.check_output([exe], cwd=folder, text=True, timeout=180)
        (folder / ("budget_" + mode + ".csv")).write_text("threads,owners,empty,bytes\n" + data, newline="\n")
    check(folder)
