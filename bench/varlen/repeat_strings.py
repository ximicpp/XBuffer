"""Second run of the same binaries in reverse order with longer timed loops."""
import csv
from pathlib import Path
import subprocess as sp
import sys

from review_stable import MODES, PADS, pin
from string_growth import summarize


def repeat(build, out):
    out.mkdir()
    pin(6)
    with (out / "repeat_strings.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn pad tag mode proxy reserve length bytes steps ns".split())
        for turn in range(4):
            for mode in MODES[::-1]:
                for i in range(3, -1, -1):
                    pad = PADS[i]
                    order = ("current", "ref") if (i + turn // 2) % 2 == 0 else ("ref", "current")
                    for tag in order:
                        exe = build / f"{tag}_{mode}_{pad}.exe"
                        rows = sp.check_output([exe, "1536"], text=True)
                        for off, *r in csv.reader(rows.splitlines()):
                            assert int(off) == (mode == "off")
                            w.writerow([turn, pad, tag, mode, *r])
                f.flush()
    with (out / "repeat_strings_summary.csv").open("x", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(summarize(out / "repeat_strings.csv", rounds=1536))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 3:
        sys.exit("repeat_strings.py STRING_BUILD NEW_DIRECTORY")
    repeat(*map(Path, sys.argv[1:]))
