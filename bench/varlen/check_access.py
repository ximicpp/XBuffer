"""Replay the typed proxy experiments and the final owner comparisons."""
from itertools import product
from pathlib import Path
import random
from statistics import median
import sys

from check_callbacks import saturation
from check_controls import common, layout
from check_hot import read
from review_stable import MODES, PADS

FIRST = "older safe n v nv i iv f fn fv s si sn sv b bn bv q qn r rn rv"
SECOND = "older safe sn fv ca cb cc cd e en ea d dn da p pn pa m mn ma h hn ha"
MASS = "older safe sn fv rv bn fn n"
COPIES = "older safe ca cb da ea en ma"
LOOKUP_SPLIT = "older safe ca cb da en z za zb w wa wb xa xb ya yb ka kb"
MASS_SPLIT = "older safe en za zb wa wb ka kb ca"
WORK = {
    "lifetime": (256, 256), "one_write": (256, 33152),
    "read": (8192, 139281), "write": (8192, 8192),
    "cached_read": (8192, 139281), "cached_write": (8192, 8192),
    "read_write": (8192, 973574161), "short": (2048, 218129),
}


COMMON = {
    "create_inline": (256, 25855), "assign5k": (32, 166272), "assign12k": (32, 386816),
    "hint12k": (64, 773632), "str_append16": (32, 7008), "str_replace32": (16, 34176),
    "append1": (128, 30272), "append4": (32, 6128), "append16": (16, 3128),
    "append200": (3, 1119), "default16": (16, 3128), "default200": (3, 1119),
    "preres200": (3, 1119), "room200": (3, 1119), "room16": (64, 14048),
    "vec2048": (16, 33112), "reserve2048": (16, 33112), "wire": (16, 192240),
    "hot_edit": (8192, 33558528), "hot_proxy": (8192, 33558528), "hot_str64": (2048, 224256),
}


def lookups(root, name, variants, turns, ms, work=WORK):
    rows = iter(read(root, name))
    sampled = {}
    for turn in range(turns):
        jobs = list(product(MODES, PADS))
        random.Random(197 + turn).shuffle(jobs)
        for mode, pad in jobs:
            order = variants.split()
            seed = 920 + PADS.index(pad) + 100 * MODES.index(mode) + turn // 2 * 400
            random.Random(seed).shuffle(order)
            for tag in reversed(order) if turn % 2 else order:
                for case, (batch, checksum) in work.items():
                    row = next(rows)
                    assert (int(row["turn"]), row["mode"], int(row["pad"]), row["tag"], row["case"]) == (
                        turn, mode, pad, tag, case)
                    assert int(row["batch"]) == batch and int(row["checksum"]) == checksum
                    elapsed, reps = int(row["elapsed"]), int(row["reps"])
                    assert elapsed >= ms * 1_000_000 and reps > 0
                    sampled.setdefault((tag, mode, case), []).append(elapsed / reps / batch)
    assert next(rows, None) is None
    assert all(len(v) == len(PADS) * turns for v in sampled.values())
    return {key: median(times) for key, times in sampled.items()}


def pilots(root):
    lookups(root, "lookup", FIRST, 3, 9)
    lookups(root, "copies", SECOND, 2, 7)
    lookups(root, "split", LOOKUP_SPLIT, 2, 7)
    layout(root, "lookup_layout", MASS, 1, (0, 1, 4), 3)
    saturation(root, "lookup_scan", MASS, 1, 10)
    layout(root, "copies_layout", COPIES, 1, (0, 1, 4), 3)
    saturation(root, "copies_scan", COPIES, 1, 10)
    layout(root, "split_layout", MASS_SPLIT, 1, (0, 1, 4), 3)
    saturation(root, "split_scan", MASS_SPLIT, 1, 10)
    lookups(root, "common_screen", MASS_SPLIT, 2, 7, COMMON)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_access.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    assert (root / "slots" / "repeat_summary.csv").is_file()
    common(root)
    pilots(root)
    print("Proxy, owner, control, saturation and layout checks passed")
