"""Replay the Windows VM, single-thread screen and handoff evidence from G16."""
from itertools import product
from pathlib import Path
from random import Random
from statistics import median
import sys

import check_hot
import owner_workers
import region_reuse
import region_offsets


def vm(root):
    cases = [(0, 0, 1), (1, 0, 1), (0, 0, 4), (0, 0, 16),
             (0, 1, 4), (0, 1, 16), (0, 2, 16), (0, 3, 16)]
    data = check_hot.read(root, "vm_open")
    assert len(data) == 12 * len(cases) * 2
    rows = iter(data)
    for turn in range(12):
        order = list(cases)
        Random(516 + turn).shuffle(order)
        for rw, mode, batch in order:
            for i in range(2):
                r = next(rows)
                assert [int(r[k]) for k in "turn n rw mode batch pass".split()] == [
                    turn, 32768, rw, mode, batch, i]
                assert int(r["hints"]) == (32768 // batch if mode == 1 else 0)
                assert min(float(r[k]) for k in ("reserve_ns", "activate_ns", "decommit_ns")) > 0
    for case in cases:
        a = [r for r in data if tuple(int(r[k]) for k in ("rw", "mode", "batch")) == case]
        print("VM", *case, *[round(median(float(r[field]) for r in a if r["pass"] == i), 1)
                              for field, i in (("activate_ns", "0"), ("activate_ns", "1"),
                                               ("decommit_ns", "0"))])


def screen(root, name, seed, tags, patterns=(0,)):
    rows = check_hot.read(root, name + "_screen")
    configs = list(product(("off", "on"), (0, 1, 16, 32)))
    jobs = list(product(tags.split(), configs, patterns))
    assert len(rows) == 2 * len(jobs) * 3
    warm = {job: [] for job in jobs}
    data = iter(rows)
    for turn in range(2):
        order = list(jobs)
        Random(seed + turn).shuffle(order)
        for job in order:
            tag, (mode, pad), pattern = job
            for cycle in range(3):
                r = next(data)
                assert tuple(r[k] for k in "turn tag mode pad pattern cycle".split()) == (
                    str(turn), tag, mode, str(pad), str(pattern), str(cycle))
                assert abs(float(r["pair"]) - float(r["create"]) - float(r["destroy"])) < 0.0002
                assert float(r["full"]) > float(r["pair"]) > 0
                if cycle:
                    warm[job].append(r)
    for tag in tags.split():
        def medians(field):
            return [median(float(r[field]) for r in warm[tag, config, 0]) for config in configs]
        print(name, tag, *[round(median(medians(k)), 1) for k in ("pair", "full")],
              round(min(medians("destroy"))), round(max(medians("destroy"))))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_handoff.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    vm(root)
    screen(root, "return", 659, "old p w h e r pr hr er b br")
    screen(root, "defer", 913, "old d1 d4 d8 d16 d0 w1 w8 t8")
    screen(root, "handoff", 164, "ref add acut asplit full cut split cold", (0, 1, 3))
    screen(root, "counter", 315, "ref ap apb aps fp fpb fps af ff", (0, 1, 3))
    owner_workers.check(root)
    region_reuse.check(root)
    region_reuse.check(root / "direct")
    region_offsets.check(root)
    check_hot.replay_pairs(root, False)
    check_hot.replay_tails(root)
    print("Worker, region, screen, VM, mixed and long-tail checks passed")
