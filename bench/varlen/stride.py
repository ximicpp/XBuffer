"""Control for page-table and first-touch costs on Windows x64."""
import csv
from pathlib import Path
import subprocess
import sys

if __name__ != "__main__" or len(sys.argv) != 2 or not __debug__:
    sys.exit("usage: python stride.py NEW_DIRECTORY")
here = Path(__file__).resolve().parent
out = Path(sys.argv[1]).resolve()
out.mkdir()
exe = out / "stride.exe"
subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                "/bigobj", "/O2", "/MT", "/DNDEBUG", "/EHsc", "/I" + str(here.parents[1]),
                "/Fe:stride.exe", here / "stride.cpp"], cwd=out, check=True)
steps = [1, 2, 16, 64, 128, 256, 512, 1024]
cases = [(1, 1, 2)] + [(s, 1, 0) for s in steps] + [(1024, n, 1) for n in (1, 2, 4)]
with (out / "stride.csv").open("w", newline="") as f:
    w = csv.writer(f, lineterminator="\n")
    for i, case in enumerate(cases):
        result = subprocess.check_output([exe, "32768", *map(str, case)], text=True)
        header, *rows = csv.reader(result.splitlines())
        assert [r[4] for r in rows] == ["reserve", "commit", "touch_one", "touch_all"] + [
            "hot"] * 7 + ["decommit", "release"]
        if i == 0:
            w.writerow(header)
        w.writerows(rows)
