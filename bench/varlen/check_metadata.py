"""Check G16 bounded descriptor reuse, both build modes and all archived phase timings."""
from pathlib import Path
import sys

import batch_budget
import descriptor_pairs
import host_storage
import recheck_tails
from check_batches import revisions
from check_controls import inventory, repeats
from check_hot import read, replay_tails
from check_lengths import operations
from review_stable import MODES


def screen(root):
    tags = ["ref", "split", "pool", "vm", "both"]
    rows = iter(read(root, "metadata_screen"))
    for turn in range(5):
        for cap in (0, 960) if turn % 2 else (960, 0):
            for mode in MODES if turn % 2 else MODES[::-1]:
                i = (turn + 2 * (mode == "on")) % len(tags)
                order = tags[i:] + tags[:i]
                for pos, tag in enumerate(order if mode == "off" else order[::-1]):
                    for wave in range(4):
                        r = next(rows)
                        assert [int(r[k]) for k in ("turn", "pos", "cap", "cycle")] == [turn, pos, cap, wave]
                        assert r["tag"] == tag and r["mode"] == mode
                        assert float(r["full"]) > float(r["pair"]) == round(float(r["create"]) + float(r["destroy"]), 4)
                        assert min(float(r[k]) for k in ("c99", "d99", "trim")) > 0
    assert next(rows, None) is None


def check_current(root):
    for mode in MODES:
        expected = [(cap, n, "ok") for cap in (256, 960, 4194240) for n in (2, 130, 264)]
        rows = read(root, "refusal_" + mode)
        assert [(int(r["limit"]), int(r["owners"]), r["result"]) for r in rows] == expected
    batch_budget.check(root)
    inventory(root)
    operations(root)
    repeats(root, ((0, "g15"), (960, "g14")))
    repeats(root / "slots", ((0, "g14"), (256, "g14")))
    revisions(root)
    replay_tails(root, 2048)
    host_storage.check(root)
    descriptor_pairs.check(root)
    recheck_tails.check(root)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_metadata.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    screen(root)
    check_current(root)
    print("Descriptor reuse, control blocks, ordinary operations, owner phases and tails verified")
