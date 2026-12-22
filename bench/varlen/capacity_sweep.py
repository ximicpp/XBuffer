"""Measure actual capacity cliffs with G16's density.py images, one process at a time."""
import csv
import json
from pathlib import Path
from statistics import median
import subprocess
import sys

from mass import MODES, digest, pin

CAPS = [256, 448, 960, 1984, 4032, 4033, 16320, 65472, 262080, 1048512, 2097088, 4194240, 0]
N = 32768
FIELDS = "turn mode maximum observe cycle create destroy pair full check c99 d99 used".split()


def measure(build, output):
    pin(6)
    output.mkdir()
    images = json.loads((build / "manifest.json").read_text())
    for mode in MODES:
        stem = "g16_" + mode
        assert digest(build / (stem + ".exe")) == images[stem]
    with (output / "sweep.csv").open("x", newline="") as f, (output / "pages.csv").open("x", newline="") as mem:
        rows, pages = [csv.writer(x, lineterminator="\n") for x in (f, mem)]
        rows.writerow(FIELDS)
        pages.writerow("mode maximum mapped commit resident private working_set logical used".split())
        for turn in range(5):
            for mode in (MODES if turn % 2 else MODES[::-1]):
                seq = CAPS if (turn + (mode == "off")) % 2 else CAPS[::-1]
                observe = int(turn == 4)
                for cap in seq:
                    exe = build / ("g16_" + mode + ".exe")
                    data = subprocess.check_output([exe, str(N), str(cap), "3", str(observe)], text=True)
                    work = {}
                    for item, *v in csv.reader(data.splitlines()):
                        if item == "time":
                            cycle, c, d, c99, d99, used = v
                            assert int(used) == 72 * N
                            rows.writerow([turn, mode, cap, observe, cycle, c, d, float(c) + float(d),
                                           *work[cycle], c99, d99, used])
                        if item == "work":
                            work[v[0]] = v[2], v[1]
                        if item == "mem" and v[:2] == ["0", "live"]:
                            pages.writerow([mode, cap, *v[4:9], v[3], v[2]])
                    assert len(work) == 3
            print("sweep", turn, flush=True)
    check(output, True)


def check(output, save=False):
    def read(name):
        with (output / name).open(newline="") as f:
            return list(csv.DictReader(f))

    times, pages = read("sweep.csv"), read("pages.csv")
    assert len(times) == 5 * len(CAPS) * 2 * 3 and len(pages) == len(CAPS) * 2
    table = ["maximum cold_pair warm_pair cold_full warm_full mapped_mib commit_mib resident_mib private_mib".split()]
    for cap in CAPS:
        row = [cap]
        for phase in ("pair", "full"):
            for cycle in (0, 2):
                cells = [r for r in times if int(r["maximum"]) == cap and not int(r["observe"])
                         and int(r["cycle"]) == cycle]
                assert len({(r["mode"], r["turn"]) for r in cells}) == len(cells) == 8
                assert all(int(r["used"]) == N * 72 and float(r["create"]) + float(r["destroy"]) ==
                           float(r["pair"]) < float(r["full"]) for r in cells)
                row.append(round(median(float(r[phase]) for r in cells), 3))
        live = [r for r in pages if int(r["maximum"]) == cap]
        width = 1 << ((cap or 4194240) + 63).bit_length()
        assert len(live) == 2 and all(int(r["mapped"]) == width * N and
                                     int(r["commit"]) == min(width, 4096) * N and
                                     int(r["used"]) == N * 72 for r in live)
        for name in ("mapped", "commit", "resident", "private"):
            row.append(round(median(int(r[name]) for r in live) / 1048576, 3))
        table.append(row)
    path = output / "sweep_summary.csv"
    if save:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 3):
        sys.exit("usage: capacity_sweep.py [G16_BUILD] DATA")
    if len(sys.argv) == 2:
        check(Path(sys.argv[1]))
    else:
        measure(*map(Path, sys.argv[1:]))
