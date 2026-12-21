"""Measure grouped private allocations and page-file sections after compilation."""
import csv
from pathlib import Path
import random
import subprocess
import sys

from mass import pin

if __name__ != "__main__" or len(sys.argv) != 3 or not __debug__:
    sys.exit("usage: python vm_sparse.py EXE NEW_CSV")

pin(6)
with Path(sys.argv[2]).open("x", newline="") as f:
    writer = csv.writer(f, lineterminator="\n")
    writer.writerow(("turn position mode n reserve commit_touch decommit release reserve_private reserve_system "
                     "live_private live_ws live_system end_private end_ws end_system").split())
    for turn in range(9):
        order = list(range(4))
        random.Random(616 + turn).shuffle(order)
        for pos, mode in enumerate(order):
            raw = subprocess.check_output([sys.argv[1], str(mode), "32768"], text=True)
            row = next(csv.reader(raw.splitlines()))
            assert len(row) == 14 and int(row[0]) == mode and row[1] == "32768"
            writer.writerow([turn, pos, *row])
        f.flush()
