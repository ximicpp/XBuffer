"""G21 sensitivity control. Match the caller section offsets, including the 16-byte intermediate points."""
import csv
from pathlib import Path
import shutil
import sys

from check_g19 import describe
from check_hot import read
import nested_layout as layout
from nested_shape import code
from nested_trace import G21

TAGS = list(G21[1:])
TURNS, MS, SEED = 8, 6, 5211


def prepare(build, fine, root):
    build.mkdir()
    old, new = TAGS
    with (fine / old / "positions.csv").open() as f:
        target = int(next(csv.DictReader(f))["nested"])
    with (fine / new / "positions.csv").open() as f:
        origin = int(next(csv.DictReader(f))["nested"])
    lead = target - origin
    assert lead > 0 and lead % 16 == 0
    shutil.copytree(fine / old, build / old)
    layout.prepare(build / new, root, layout.FINE, lead=lead)
    assert code(build / new / "-1.exe") == code(fine / new / "-1.exe")
    with (build / new / "positions.csv").open() as f:
        linked = list(csv.DictReader(f))
    assert [int(r["nested"]) for r in linked[1:]] == [target + n for n in layout.FINE[1:]]


def check(out, save=False):
    old, new = [read(out, tag) for tag in TAGS]
    lead = int(old[0]["nested"]) - int(new[0]["nested"])
    assert lead > 0
    assert [r["nested"] for r in old[1:]] == [r["nested"] for r in new[1:]]
    layout.check(out, TAGS, TURNS, MS, save, layout.FINE, SEED, leads={TAGS[1]: lead})
    describe([out], TAGS, layout.FINE[1:], ("default16", "room16", "append16", "append200"))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 4, 5):
        sys.exit("usage: nested_match.py DIRECTORY [--prepare FINE G21 | --measure OUTPUT]")
    path = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 2:
        check(path)
    elif len(sys.argv) == 5 and sys.argv[2] == "--prepare":
        prepare(path, Path(sys.argv[3]).resolve(), Path(sys.argv[4]).resolve())
    elif len(sys.argv) == 4 and sys.argv[2] == "--measure":
        output = Path(sys.argv[3]).resolve()
        layout.measure(path, output, TAGS, TURNS, MS, layout.FINE, SEED)
        check(output, True)
    else:
        sys.exit("invalid arguments")
