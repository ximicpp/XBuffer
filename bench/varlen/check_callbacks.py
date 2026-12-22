"""Replay control-allocation and mapping-return experiments on G16."""
from itertools import product
from pathlib import Path
import random
import sys

from check_controls import common, layout
from check_hot import read
from review_stable import MODES, PADS
from region_reuse import FIELDS, metrics


def saturation(root, name, variants, turns, cycles):
    rows = read(root, name)
    index = 0
    for turn in range(turns):
        jobs = list(product((65536, 69632), MODES, PADS))
        random.Random(723 + turn).shuffle(jobs)
        for n, mode, pad in jobs:
            order = variants.split()
            random.Random(621 + n + PADS.index(pad) + 100 * MODES.index(mode)).shuffle(order)
            for tag in reversed(order) if turn else order:
                run = rows[index:index + cycles]
                for r in run:
                    assert (int(r["turn"]), int(r["n"]), r["mode"], int(r["pad"]), r["tag"]) == (
                        turn, n, mode, pad, tag)
                    assert min(int(r["create_ns"]), int(r["destroy_ns"])) > 0
                fields = [{k: r["noexc" if k == "no_exceptions" else k] for k in FIELDS.split()} for r in run]
                metrics(fields, (n, cycles, 0, 0), mode)
                index += cycles
    assert len(rows) == index


def pilots(root):
    saturation(root, "control_scan", "ref control rotate both fixed push pull quiet early earlyfast earlyowner", 2, 12)
    saturation(root, "save_scan", "ref both fixed solo simple share inner lean leanp head tail copy push", 1, 10)
    layout(root, "save_layout", "ref both fixed simple copy share leanp head", 2, (0, 1, 3), 3)
    layout(root, "root_layout", "both fixed simple pf ps pc bf bs cf cs hf hs qf qs", 1, (0, 1), 3)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_callbacks.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    assert (root / "slots" / "repeat_summary.csv").is_file()
    common(root)
    pilots(root)
    print("Control, saturation, access, cache and layout checks passed")
