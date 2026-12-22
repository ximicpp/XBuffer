"""Replay the G16 host-page and reuse results from CSVs without MSVC or a Windows VM."""
from pathlib import Path
from statistics import median
import sys

import batch_budget
import demand_waves
import density
import host_faults
import host_placements
import host_storage
import repeat_stride
import reserve_protection
from check_batches import revisions
from check_controls import inventory, repeats
from check_hot import read, replay_tails
from check_lengths import operations
from check_medium import verify
from review_stable import MODES


def mass_pairs(root):
    # Compare the same process triplets. A ratio of separate medians
    # can have the opposite sign to a median of paired ratios.
    rows = iter(read(root, "mass_time"))
    for n, limit in density.CASES:
        samples = {}
        for turn, order in enumerate(density.ORDERS + [density.TAGS]):
            probe = turn == len(density.ORDERS)
            for mode in MODES if turn % 2 else MODES[::-1]:
                for pos, tag in enumerate(order):
                    for cycle in range(3):
                        r = next(rows)
                        assert (r["mode"], r["tag"]) == (mode, tag)
                        assert [int(r[k]) for k in ("count", "limit", "observe", "round", "pos", "cycle", "used")] == [
                            n, limit, int(probe), turn, pos, cycle, n * 72]
                        if not probe:
                            samples[turn, mode, tag, cycle] = float(r["create_ns"]) + float(r["destroy_ns"])
        if n in (65536, 131072) and not limit:
            for ref in ("g14", "g15"):
                for cycle in (0, 2):
                    changes = [100 * (samples[t, m, "g16", cycle] / samples[t, m, ref, cycle] - 1)
                               for t in range(len(density.ORDERS)) for m in MODES]
                    print(n, ref, "cycle", cycle, "paired %", round(median(changes), 2),
                          "wins", sum(v < 0 for v in changes), "of", len(changes))
    assert next(rows, None) is None


def spacing_pairs(folder):
    raw = folder / "repeat_stride.csv"
    verify(folder / "repeat_stride_summary.csv", repeat_stride.summarize(raw, repeat_stride.SPACING), 42)
    rows = iter(read(folder, "repeat_stride"))
    samples = {}
    for turn, step, _ in repeat_stride.plan(repeat_stride.SPACING):
        run = [float(next(rows)["ns"]) for _ in repeat_stride.PHASES]
        samples[turn, step] = run[1] + run[2], median(run[4:11]), sum(run[:3] + run[-2:])
    reference = repeat_stride.SPACING[0][0]
    for step, _ in repeat_stride.SPACING[1:]:
        for i, metric in enumerate(("activation", "hot", "start through release")):
            delta = [100 * (samples[t, step][i] / samples[t, reference][i] - 1)
                     for t in range(2 * len(repeat_stride.SPACING))]
            print(step, metric, "paired %", round(median(delta), 2),
                  "wins", sum(x < 0 for x in delta), "of", len(delta))


def check(root):
    for mode in MODES:
        refused = read(root, "refusal_" + mode)
        assert [(int(r["limit"]), int(r["owners"]), r["result"]) for r in refused] == [
            (cap, n, "ok") for cap in (256, 960, 4194240) for n in (2, 130, 264)]
        budgets = read(root, "demand_" + mode)
        assert [(r["case"], int(r["parameter"]), int(r["owners"])) for r in budgets] == (
            [("refusal", 0, 2049)] + [("refusal", i, 1025) for i in range(1, 6)]
            + [("workers", 8, 2056)] * 5 + [("handoff", 2, 2048)])
    batch_budget.check(root)
    mass_pairs(root)
    inventory(root)
    operations(root)
    operations(root / "direct", ("g15", "previous", "g16"))
    repeats(root, ((0, "g15"), (960, "g14")))
    repeats(root / "slots", ((0, "g14"), (256, "g14")))
    revisions(root)
    revisions(root / "again")
    replay_tails(root, 2048)
    replay_tails(root / "repeat", 4096)
    host_storage.check(root)
    host_faults.check(root)
    host_placements.check(root)
    demand_waves.check(root, demand_waves.CASES, adaptive_before=True)
    demand_waves.check(root / "widths", demand_waves.WIDTHS, adaptive_before=True)
    spacing_pairs(root / "spacing")
    reserve_protection.check(root / "protection")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_host_pages.py RESULTS_DIRECTORY")
    check(Path(sys.argv[1]))
    print("Verified host arrays, cache limits, operation pairs, growth tails and sparse spacing")
