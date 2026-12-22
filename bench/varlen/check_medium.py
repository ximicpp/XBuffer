"""Validate the overlap-safe append experiments and all G16 regression measurements."""
import csv
from pathlib import Path
import sys

import check_metadata
from check_hot import replay_tails
import live_reset
import repeat_stride
import string_growth

PROBE = (1, 8, 16, 24, 31, 32, 33, 38, 43, 47, 48, 49, 52, 57, 60, 62, 63, 64)


def verify(summary, expected, count):
    assert len(expected) == count + 1
    with summary.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, r)) for r in expected]


def strings(root):
    for stem, rounds, count in (("strings", 512, 104), ("repeat_strings", 1536, 104),
                                ("screen23_strings", 512, 208)):
        data = string_growth.summarize(root / (stem + ".csv"), rounds)
        verify(root / (stem + "_summary.csv"), data, count)
    probe = string_growth.summarize(root / "probe_strings.csv", 768, PROBE)
    verify(root / "probe_summary.csv", probe, 760)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_medium.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    check_metadata.check_current(root)
    replay_tails(root / "repeat", 4096)
    verify(root / "live_reset_summary.csv", live_reset.summarize(root / "live_reset.csv"), 108)
    strings(root)
    verify(root / "repeat_stride_summary.csv", repeat_stride.summarize(root / "repeat_stride.csv"), 42)
    print("Verified independent lifetimes, retained owners, controls and append widths")
