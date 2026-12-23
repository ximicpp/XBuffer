"""Recompute G20 timing summaries and check the independent behavioral controls."""
import json
from pathlib import Path
from statistics import median
import sys

from check_g19 import (by_address, describe, leave_one_out, ordinary_replay, population_pairs,
                       positions, repeatability, stats)
from check_hot import read, replay_tails
import nested_factor
import nested_init
import nested_layout as layout
import nested_shape
from nested_trace import G20, check as check_trace


TAGS = ["g19", "g20"]
CASES = ("default16", "room16")
PILOTS = [("g19 first fresh reset clear retest unbound combined null", 3265),
          ("g19 fold value lambda common fold_first fold_clear", 7159)]
RUNS = [("main", 10, 9, 2001), ("second", 6, 5, 2002), ("third", 6, 5, 2003)]
FINE = [("fine", 10, 6, 2031), ("fine2", 6, 5, 2032), ("fine3", 6, 5, 2033)]
REPEAT = [("fourth", 10, 6, 2041), ("fifth", 10, 6, 2042)]


def decompose(runs, tags, case, offsets=layout.OFFSETS[1:]):
    """Substitute the numerator first, then the minimum, in 100 * range / min."""
    a, b = [stats(positions(runs, t, case, offsets)) for t in tags]
    middle = 100 * b[3] / a[0]
    print(case, "spread change pp from range, minimum", round(middle - a[4], 3), round(b[4] - middle, 3))
    leave_one_out(runs, tags, case, offsets)
    repeatability(runs, tags, case, offsets)
    by_address(runs, tags, offsets, case)


def drift(runs, case, offsets):
    """Secondary check only. Divide each point by that build's same-turn median."""
    for tag in TAGS:
        normalized, ranges = [], []
        for run in runs:
            turns = {}
            for row in read(run, "samples"):
                if row["tag"] != tag or row["case"] != case or row["offset"] == "-1":
                    continue
                ns = int(row["elapsed"]) / int(row["reps"]) / int(row["batch"])
                turns.setdefault(row["turn"], {})[int(row["offset"])] = ns
            centers = [median(v.values()) for v in turns.values()]
            ranges.append((round(min(centers), 2), round(max(centers), 2)))
            normalized.append([median(v[n] / c for v, c in zip(turns.values(), centers, strict=True))
                               for n in offsets])
        pooled = [median(x) for x in zip(*normalized, strict=True)]
        print(case, tag, "turn medians min/max ns", ranges, "centered spread %", round(stats(pooled)[4], 3))


def controls(root):
    prior = root.parent / "g19"
    historical = [prior / name for name, *_ in RUNS]
    print("Original G18 to G19")
    describe(historical, ["g18", "g19"], layout.OFFSETS[1:])
    for case in CASES:
        decompose(historical, ["g18", "g19"], case)
    before = root / "before"
    layout.check(before, ["g18", "g19"], 8, 6, seed=20901)
    for t in ("g18", "g19"):
        assert read(before, t) == read(historical[0], t)
    for i, (names, seed) in enumerate(PILOTS, 1):
        folder = root / "pilot" / str(i)
        layout.check(folder, names.split(), 6, 4, seed=seed)
        assert read(folder, "g19") == read(before, "g19")
    for directory in (before, root):
        print("Capacity, batch and placement", directory.name)
        nested_factor.check(directory / "factor")


def placements(root):
    for configs, offsets in [(RUNS, layout.OFFSETS), (FINE, layout.FINE)]:
        runs = []
        for name, turns, ms, seed in configs:
            run = root / name
            layout.check(run, TAGS, turns, ms, offsets=offsets, seed=seed)
            if runs:
                for tag in TAGS:
                    assert read(run, tag) == read(runs[0], tag)
            runs.append(run)
        print("Three schedules,", len(offsets) - 1, "positions")
        describe(runs, TAGS, offsets[1:], CASES + ("append16", "append200", "reserve2048"))
        for case in CASES:
            decompose(runs, TAGS, case, offsets[1:])
            drift(runs, case, offsets[1:])
        if offsets == layout.FINE:
            print("Intermediate positions")
            describe(runs, TAGS, range(16, layout.GAP, 32))
            repeats = []
            for name, turns, ms, seed in REPEAT:
                run = root / name
                layout.check(run, TAGS, turns, ms, offsets=offsets, seed=seed)
                for tag in TAGS:
                    assert read(run, tag) == read(runs[0], tag)
                repeats.append(run)
            print("Two extra schedules")
            describe(repeats, TAGS, offsets[1:], CASES)
            print("All five schedules")
            describe(runs + repeats, TAGS, offsets[1:], CASES)
            for case in CASES:
                decompose(runs + repeats, TAGS, case, offsets[1:])
                drift(runs + repeats, case, offsets[1:])


def shape(root, ordinary, population, fixed):
    path = root / "shape"
    nested_shape.check(path, ordinary, population, G20, fixed)
    _, old, current = read(path, "shape")
    assert old["normalized"] == read(root.parent / "g19/shape", "shape")[-1]["normalized"]
    assert int(current["lines"]) < int(old["lines"])
    append = read(path, "append")
    for tag in TAGS:
        block = [r for r in append if r["tag"] == tag]
        entries = [int(r["entry"]) for r in block]
        assert entries == list(range(entries[0], entries[-1] + 1))
        spills = sum("raw$" in r["instruction"] or "alloc$" in r["instruction"] for r in block)
        print(tag, "in-capacity region, entries and named stack references", len(entries), spills)
        assert (spills > 0) == (tag == "g19")
    agreement = read(path, "agreement")
    assert [(r["tag"], int(r["offset"])) for r in agreement] == [(t, n) for t in TAGS for n in layout.OFFSETS]
    for r in agreement:
        assert r["pilot"] == r["main"] == r["fine"] and len(bytes.fromhex(r["main"])) == 32
        if r["offset"] == "-1":
            assert r["main"] == (old if r["tag"] == "g19" else current)["reference"]


def check(root):
    controls(root)
    placements(root)
    prior = root.parent / "g19"
    nested_init.check(root)
    check_trace(root, True, G20)
    rows = read(root, "trace")
    for tag in ("g18", "g19"):
        assert [r for r in rows if r["tag"] == tag] == [r for r in read(prior, "trace") if r["tag"] == tag]
    assert [dict(r, tag="g20") for r in rows if r["tag"] == "g19"] == [r for r in rows if r["tag"] == "g20"]
    ordinary_replay(root / "ordinary", G20)
    population_pairs(root / "population")
    replay_tails(root / "tails", 2048, tuple(TAGS))
    raw = json.loads((root / "ordinary/raw.json").read_text())
    assert raw["ms"] == 18 and raw["cpu"] == 6
    ordinary = raw["manifest"]
    population = json.loads((root / "population/manifest.json").read_text())
    assert "reverse" not in population
    assert json.loads((root / "population/reverse/manifest.json").read_text()) == {**population, "reverse": True}
    fixed = json.loads((root / "tails/manifest.json").read_text())
    shape(root, ordinary, population, fixed)
    headers = ordinary["headers"]
    previous = json.loads((prior / "ordinary/raw.json").read_text())["manifest"]["headers"]
    for t in ("g18", "g19"):
        assert headers[t] == previous[t]
    for t, role in zip(TAGS, ("g9", "next"), strict=True):
        assert population["headers"][t] == headers[t] == fixed["headers"][role]
    assert headers["g19"].keys() == headers["g20"].keys()
    assert {k for k, h in headers["g19"].items() if h != headers["g20"][k]} == {"xbuffer_schema_hash.hpp"}
    for prefix in ("", "skew_"):
        assert fixed["traces"][prefix + "g9"] == fixed["traces"][prefix + "next"]
    pressure = read(root, "pressure")
    oracle = [r for r in read(prior, "pressure") if r["tag"] == "g19"]
    assert len(pressure) == 144 and len(oracle) == 48
    for t in G20:
        assert [dict(r, tag=t) for r in oracle] == [r for r in pressure if r["tag"] == t]
    for mode in ("on", "off"):
        for prefix in ("demand_", "demand_page_", "refusal_"):
            assert read(root, prefix + mode) == read(prior, prefix + mode)
    checks = read(root, "verification")
    assert len(checks) == 26 and all(r["outcome"] == "pass" for r in checks)
    assert checks[0]["observed"].endswith("0 tests failed out of 346")
    print("G20 replay passed")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: check_g20.py G20_RESULTS")
    check(Path(sys.argv[1]))
