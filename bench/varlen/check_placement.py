"""Recompute the G16 placement controls and check the order of variant screens."""
from itertools import product
from pathlib import Path
from random import Random
import sys

import check_hot
import owner_workers
import region_offsets
import region_reuse
import relative_layout


def integer(root, filename, variants, modes, counts, cycles):
    data = check_hot.read(root, filename)
    index = 0
    for turn in range(2):
        order = list(product(counts, variants.split(), modes))
        Random(761 + turn).shuffle(order)
        for count, tag, mode in order:
            rows = data[index:index + cycles]
            index += cycles
            for r in rows:
                assert (r["turn"], r["n"], r["tag"], r["mode"]) == (str(turn), str(count), tag, mode)
                assert min(int(r[k]) for k in ("create_ns", "destroy_ns")) > 0
            region_reuse.metrics(rows, (count, cycles, 0, 0), mode)
    assert len(data) == index


def mixed(root, filename, variants, seed, turns):
    data = check_hot.read(root, filename)
    index = 0
    for turn in range(turns):
        order = list(product(variants.split(), ("off", "on"), (0, 1, 16, 32), (0, 1, 3)))
        Random(seed + turn).shuffle(order)
        for tag, mode, pad, pattern in order:
            for cycle in range(3):
                r = data[index]
                index += 1
                assert tuple(r[k] for k in "turn tag mode pad pattern cycle".split()) == (
                    str(turn), tag, mode, str(pad), str(pattern), str(cycle))
                assert abs(float(r["create"]) + float(r["destroy"]) - float(r["pair"])) < 0.0002
                assert float(r["full"]) > float(r["pair"]) > 0
    assert len(data) == index


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_placement.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    modes = ("off", "on")
    tags = "ref ai iw aiw ir air iwr aiwr ip aip il ail"
    integer(root, "screen14", "base ref t p l tp tl x a h u", ("on",), (65536, 69632), 12)
    integer(root, "probe14", "base ref a u au p ap i g f r s ai ui up ul", modes, (65536,), 9)
    integer(root, "fusion14", tags, modes, (65536,), 9)
    mixed(root, "hot14", "base ref i ai u", 1925, 2)
    mixed(root, "fusedhot14", tags, 3014, 1)
    for sub in ("before", "fine", "inline", "candidate"):
        relative_layout.replay(root / sub, sub == "fine")
    owner_workers.check(root)
    region_reuse.check(root)
    region_offsets.check(root)
    region_reuse.check(root / "prior")
    region_offsets.check(root / "prior")
    check_hot.replay_pairs(root, False)
    check_hot.replay_tails(root)
    print("Placement, screen, cache, mixed and long-tail checks passed")
