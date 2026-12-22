"""Replay the G16 batch descriptor fix measurements from the published CSVs."""
from pathlib import Path
from statistics import median
import sys

from check_controls import inventory, repeats
from check_hot import read, replay_tails
from check_lengths import operations
from review_stable import MODES


def revisions(root):
    # compare_ranges.py keeps its original column names. grouped is the
    # last G16 before the fix, range is the one with isolated descriptors.
    rows = iter(read(root, "revisions"))
    groups = {}
    for turn in range(12):
        for limit in (0, 960, 4033):
            for mode in MODES if turn % 2 else MODES[::-1]:
                first = "range" if (turn + (mode == "off")) % 2 else "grouped"
                for cycle in range(3):
                    phases = {}
                    for phase in ("full", "create", "destroy", "pair"):
                        r = next(rows)
                        assert (int(r["turn"]), r["mode"], r["first"]) == (turn, mode, first)
                        key = int(r["limit"]), int(r["cycle"]), r["phase"]
                        assert key == (limit, cycle, phase)
                        a, b = float(r["grouped_ns"]), float(r["range_ns"])
                        change = 100 * (b / a - 1)
                        assert min(a, b) > 0 and change == float(r["paired_pct"])
                        groups.setdefault(key, []).append((a, b, change))
                        phases[phase] = (a, b)
                    for full, create, destroy, pair in zip(*phases.values(), strict=True):
                        assert full > pair == create + destroy
    assert next(rows, None) is None
    for r, (key, values) in zip(read(root, "revisions_summary"), groups.items(), strict=True):
        assert (int(r["limit"]), int(r["cycle"]), r["phase"]) == key
        assert len(values) == int(r["samples"]) == 24
        assert sum(v < 0 for _, _, v in values) == int(r["faster"])
        for k, v in zip(("grouped_ns", "range_ns", "paired_pct"), zip(*values), strict=True):
            assert round(median(v), 3) == float(r[k])


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_batches.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    inventory(root)
    operations(root)
    operations(root / "repeat_common", ("g15", "prior", "g16"), common_only=True)
    repeats(root, ((0, "g15"), (960, "g14")))
    repeats(root / "slots", ((0, "g14"), (256, "g14")))
    revisions(root)
    revisions(root / "repeat_fix")
    replay_tails(root, 2048)
    print("Control inventories, ordinary operations, owner phases and growth tails verified")
