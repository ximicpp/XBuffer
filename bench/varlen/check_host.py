"""Replay the Windows owner layout and VM activation evidence."""
from pathlib import Path
import random
import sys

import activation
import descriptor_cost
import host_storage
import vector_entry
from check_batches import revisions
from check_controls import inventory, repeats
from check_hot import read, replay_tails
from check_lengths import operations
from review_stable import MODES, PADS


def screens(directory, name, tags):
    rows = iter(read(directory, name))
    for turn in range(3):
        jobs = [(m, p, n, c) for m in MODES for p in PADS
                for n, c in [(65536, 0), (65536, 960), (2048, 0)]]
        random.Random(922 + turn).shuffle(jobs)
        for mode, pad, n, limit in jobs:
            i = (turn + PADS.index(pad) + 2 * MODES.index(mode)) % len(tags)
            order = tags[i:] + tags[:i]
            for tag in order if turn % 2 == 0 else order[::-1]:
                for cycle in range(5):
                    r = next(rows)
                    assert (r["mode"], r["tag"]) == (mode, tag)
                    expected = [turn, pad, n, limit, 320 if tag == "ref" else 256, cycle]
                    assert [int(r[k]) for k in "turn pad n limit size cycle".split()] == expected
                    pair = float(r["pair"])
                    assert round(float(r["create"]) + float(r["destroy"]), 4) == pair
                    assert float(r["full"]) > pair > 0
    assert next(rows, None) is None


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_host.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    inventory(root)
    operations(root)
    repeats(root, ((0, "g15"), (960, "g14")))
    repeats(root / "slots", ((0, "g14"), (256, "g14")))
    revisions(root)
    replay_tails(root, 2048)
    screens(root, "host_screen", ["ref", "p", "g", "i", "ir"])
    screens(root, "line_screen", ["ref", "pf", "if", "if_r", "iw", "ic", "ia"])
    activation.check(root, False)
    host_storage.check(root)
    vector_entry.check(root)
    descriptor_cost.check(root)
    print("Inventory, common operations, owner phases, layouts and growth tails verified")
