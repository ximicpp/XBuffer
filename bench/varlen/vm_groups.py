"""Windows x64. Decompose the cost of 4 MiB strides without buffer objects."""
import csv
from pathlib import Path
import random
import subprocess
import sys

if __name__ != "__main__" or len(sys.argv) != 2 or not __debug__:
    sys.exit("usage: python vm_groups.py NEW_DIRECTORY")
here = Path(__file__).resolve().parent
out = Path(sys.argv[1]).resolve()
out.mkdir()
subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                "/O2", "/MT", "/EHsc", "/I" + str(here.parents[1]), "/Fe:probe.exe",
                here / "vm_groups.cpp"], cwd=out, check=True)
jobs = [(width, mode) for width in (1, 4, 16, 32, 64, 128, 512) for mode in (0, 2)]
with (out / "vm_groups.csv").open("w", newline="") as f:
    w = csv.writer(f, lineterminator="\n")
    w.writerow("round n width mode reserve commit_touch decommit release peak remaining trim".split())
    for turn in range(4):
        random.Random(16 + turn).shuffle(jobs)
        for width, mode in jobs:
            output = subprocess.check_output([out / "probe.exe", "32768", str(width), str(mode)], text=True)
            row = output.strip().split(",")
            assert len(row) == 10 and list(map(int, row[:3])) == [32768, width, mode]
            w.writerow([turn, *row])
        f.flush()
        print(turn, flush=True)
