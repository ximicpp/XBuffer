"""Replay G16 control-pool experiments and the matched cache regressions."""
from itertools import product
from pathlib import Path
import random
from statistics import median
import sys

from check_hot import read, replay_pairs, replay_tails
from review_stable import MODES, PADS
import control_pool
import owner_workers
import region_offsets
import region_reuse


def repeats(root, cases):
    data = read(root, "repeat")
    summary = read(root, "repeat_summary")
    groups = {}
    rows = iter(data)
    for turn in range(12):
        for cap, old in cases:
            for mode in MODES if turn % 2 else MODES[::-1]:
                order = (old, "g16") if (turn + int(mode == "off")) % 2 else ("g16", old)
                values = {}
                for cycle, phase in product(range(3), ("total", "create", "destroy", "pair")):
                    r = next(rows)
                    assert (int(r["limit"]), r["mode"], int(r["turn"]), r["order"]) == (
                        cap, mode, turn, "-".join(order))
                    assert (int(r["cycle"]), r["phase"], r["baseline"]) == (cycle, phase, old)
                    x, y = float(r["baseline_ns"]), float(r["g16_ns"])
                    delta = (y / x - 1) * 100
                    assert min(x, y) > 0 and delta == float(r["paired_pct"])
                    groups.setdefault((cap, cycle, phase, old), []).append((x, y, delta))
                    values[phase] = (x, y)
                    if phase == "pair":
                        assert all(a + b == pair < full for a, b, pair, full in
                                   zip(values["create"], values["destroy"], values["pair"], values["total"], strict=True))
    assert next(rows, None) is None
    for row, (key, observations) in zip(summary, groups.items(), strict=True):
        assert (int(row["limit"]), int(row["cycle"]), row["phase"], row["baseline"]) == key
        xs, ys, changes = zip(*observations)
        parts = xs, ys, changes, sorted(changes)[:12], sorted(changes)[12:]
        assert [round(median(p), 3) for p in parts] == [
            float(row[k]) for k in "ref_ns g16_ns paired_pct q1_pct q3_pct".split()]
        assert sum(z < 0 for z in changes) == int(row["faster"]) and len(changes) == int(row["pairs"]) == 24


def inventory(root):
    rows = read(root, "retention")
    keys = list(product(range(5), MODES, (0, 1), (1, 64), (0, 1)))
    for r, (turn, mode, cached, demand, trim) in zip(rows, keys, strict=True):
        assert r["mode"] == mode
        fresh = 32 * demand if cached and not trim else 0
        assert [int(r[k]) for k in "turn threads demand trim cached fresh bytes".split()] == [
            turn, 32, demand, trim, cached, fresh, 64 * fresh]


def pilot(root, probe):
    rows = read(root, "access_screen" if probe else "batch_screen")
    index = 0
    for turn in range(3 if probe else 4):
        if probe:
            jobs = [(m, (b, 0, c)) for m, c, b in product(MODES, (0, 960), (1, 2, 4))]
        else:
            jobs = list(product(MODES, control_pool.CASES))
        random.Random((2116 if probe else 2816) + turn).shuffle(jobs)
        for m, (b, h, c) in jobs:
            tags = list("012") if probe else ["ref", "8", "32", "64"]
            tags = tags[turn:] + tags[:turn]
            for tag in tags if m == "off" else reversed(tags):
                for cycle in range(6):
                    r = rows[index]
                    index += 1
                    assert (r["mode"], r["path" if probe else "tag"]) == (m, tag)
                    assert [int(r[k]) for k in "turn threads handoff limit cycle n noexc".split()] == [
                        turn, b, h, c, cycle, 32768, int(m == "off")]
                    assert int(r["hits"]) + int(r["misses"]) == 32768
                    assert (0 <= int(r["misses"]) <= 128 * h) if cycle else int(r["hits"]) == 0
                    assert all(int(r[k]) > 0 for k in ("create", "write", "verify", "destroy"))
    assert index == len(rows)


def layout(root, name, variants, turns, cases=(0,), cycles=4):
    rows = read(root, name)
    tags = variants.split()
    index = 0
    for turn in range(turns):
        jobs = list(product(MODES, PADS, cases))
        random.Random(2916 + turn).shuffle(jobs)
        for mode, pad, cap in jobs:
            i = (2 * int(mode == "on") + PADS.index(pad)) % len(tags)
            order = tags[i:] + tags[:i]
            for tag in order if not turn else reversed(order):
                for cycle in range(cycles):
                    r = rows[index]
                    index += 1
                    assert (r["mode"], r["tag"]) == (mode, tag)
                    assert [int(r[k]) for k in "turn pad cap cycle".split()] == [turn, pad, cap, cycle]
                    assert abs(float(r["create"]) + float(r["destroy"]) - float(r["pair"])) < 0.0002
                    assert float(r["full"]) > float(r["pair"]) > 0
    assert len(rows) == index


def common(root):
    repeats(root, ((0, "g15"), (960, "g14")))
    if (root / "slots").exists():
        repeats(root / "slots", ((0, "g14"), (256, "g14")))
    inventory(root)
    control_pool.check(root)
    owner_workers.check(root)
    region_reuse.check(root)
    region_offsets.check(root)
    replay_pairs(root, False)
    replay_tails(root)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_controls.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    common(root)
    pilot(root, True)
    pilot(root, False)
    layout(root, "batch_layout", "ref 8 32 64", 2, (0, 960))
    layout(root, "inline_layout", "ref b i n p ip ia ir il ins ns bs", 1)
    layout(root, "rotate_layout", "ref b f d w x di xi fi dm du xu", 1)
    print("Control inventories, pilots, worker phases, saturation and tail summaries verified")
