"""Replay the G19 matched Windows evidence. Use Python 3.11+ with assertions enabled."""
import csv
from itertools import combinations
import json
from pathlib import Path
from statistics import mean, median, pstdev, quantiles
import subprocess
import sys
from tempfile import TemporaryDirectory

import first_fit
import nested_layout
import nested_shape
import nested_trace
import typed_density
from check_hot import read, replay_tails
from check_lengths import operations


PILOTS = [
    ("g18 bound base first leaf block boundbase boundfirst boundleaf", 4, 5),
    ("g18 bound boundfirst", 10, 6),
    ("g18 bound boundnormal boundinverse boundclear boundsplit boundthin boundlikely boundfold", 6, 4),
    ("g18 bound boundkind boundzero boundswap boundseq boundshort boundloop", 6, 4),
    ("g18 tier boundblock boundraw boundtail fast", 6, 4),
    ("g18 boundcold boundarena boundend boundlimit stage slow reuse", 6, 4),
    ("g18 direct root directroot bounddirect boundroot bounddirectroot slowdirectroot tail", 6, 4),
]
TRIALS = [("main", 10, 9, 712), ("second", 6, 5, 829), ("third", 6, 5, 955)]
CASES = ("default16", "room16", "append16")


def positions(runs, tag, case, offsets):
    groups = []
    for run in runs:
        data = {int(row["offset"]): float(row[case]) for row in read(run, "medians") if row["tag"] == tag}
        groups.append([data[n] for n in offsets])
    return [median(group) for group in zip(*groups, strict=True)]


def stats(values):
    q = quantiles(values, n=10, method="inclusive")
    return (min(values), median(values), max(values), max(values) - min(values),
            100 * (max(values) / min(values) - 1), pstdev(values), 100 * (q[-1] / q[0] - 1))


def describe(runs, tags, offsets, cases=CASES):
    print("case tag min median max range spread% stddev P90/P10-1%")
    for case in cases:
        a, b = [positions(runs, t, case, offsets) for t in tags]
        for tag, values in zip(tags, (a, b), strict=True):
            print(case, tag, *(round(x, 3) for x in stats(values)))
        ratios = [100 * (y / x - 1) for x, y in zip(a, b, strict=True)]
        print("wins, median and worst %", sum(x < 0 for x in ratios), round(median(ratios), 2), round(max(ratios), 2))


def leave_one_out(runs, tags, case="default16", offsets=nested_layout.OFFSETS[1:]):
    # Remove one entire turn, the same turn across all positions and versions.
    # Keep the original rounding between the two levels of medians.
    groups = []
    for run in runs:
        data = {}
        for row in read(run, "samples"):
            if row["case"] != case or row["offset"] == "-1" or row["tag"] not in tags:
                continue
            key = row["tag"], int(row["offset"])
            time = int(row["elapsed"]) / int(row["reps"]) / int(row["batch"])
            data.setdefault(key, {})[int(row["turn"])] = time
        groups.append(data)
    deltas = []
    for i, group in enumerate(groups):
        for skip in next(iter(group.values())):
            def sample(key):
                return median(round(median(t for j, t in other[key].items() if k != i or j != skip), 3)
                              for k, other in enumerate(groups))
            a, b = [stats([sample((tag, n)) for n in offsets]) for tag in tags]
            deltas.append(b[4] - a[4])
    print(tags, "drop one turn, delta in pp min / max", round(min(deltas), 3), round(max(deltas), 3),
          "narrower", sum(d < 0 for d in deltas), "/", len(deltas))


def repeatability(runs, tags, case="default16", offsets=nested_layout.OFFSETS[1:]):
    # Remove run-wide shifts. A position consistently above (or below)
    # its run mean adds positive covariance between different schedules.
    for tag in tags:
        centered = []
        for run in runs:
            values = positions([run], tag, case, offsets)
            average = mean(values)
            centered.append([v - average for v in values])
        total = mean(v * v for row in centered for v in row)
        shared = mean(x * y for a, b in combinations(centered, 2) for x, y in zip(a, b, strict=True))
        print(tag, "mean position variance, cross-run covariance, residual (ns^2)",
              *(round(v, 3) for v in (total, shared, total - shared)))


def by_address(runs, tags, offsets, case="default16"):
    # A given pad length is not necessarily the same code-section offset
    # across versions. Keep all pads for the primary comparison.
    locations = []
    for tag in tags:
        index = {int(r["offset"]): int(r["nested"]) for r in read(runs[0], tag)}
        values = positions(runs, tag, case, offsets)
        times = {index[k]: v for k, v in zip(offsets, values, strict=True)}
        locations.append(times)
        residues = sorted({address % 64 for address in times})
        groups = {b: [v for a, v in times.items() if a % 64 == b] for b in residues}
        print(tag, "function start at zero pad, mean ns by residue mod 64", index[0],
              {k: round(mean(g), 2) for k, g in groups.items()})
    common = sorted(locations[0].keys() & locations[1].keys())
    if common:
        for tag, times in zip(tags, locations, strict=True):
            print(tag, "overlap", len(common), "range", common[0], common[-1],
                  "stats", *(round(v, 3) for v in stats([times[a] for a in common])))


def historical(root):
    runs = [root / d for d in ("layout", "pilot/layout3", "pilot/layout4")]
    offsets = nested_layout.OFFSETS[1:]
    a, b = [positions(runs, tag, "default16", offsets) for tag in ("g17", "g18")]
    span_a, span_b = max(a) - min(a), max(b) - min(b)
    old, fixed, new = (100 * span_a / min(a), 100 * span_b / min(a), 100 * span_b / min(b))
    assert [round(x, 2) for x in (old, new)] == [6.42, 7.38]
    print("Historical, span first then denominator (pp)", old, fixed, new, fixed - old, new - fixed)
    leave_one_out(runs, ["g17", "g18"])
    repeatability(runs, ["g17", "g18"])
    by_address(runs, ["g17", "g18"], offsets)


def ordinary_replay(hot, builds=nested_trace.CURRENT):
    with TemporaryDirectory() as temp:
        replay = Path(temp) / "replay"
        driver = Path(__file__).with_name("review_g14.py")
        subprocess.run([sys.executable, "-B", driver, hot, "--" + builds[-1], "--replay", replay], check=True)
        for name in ("pairs", "summary"):
            assert read(hot, name) == read(replay, name)
    operations(hot, builds)


def helper_listings(folder):
    builds = {"g18": [], "g19": []}
    for row in read(folder, "first_block"):
        code = builds[row["tag"]]
        assert int(row["entry"]) == len(code)
        code.append(row["instruction"])
    return builds["g18"], builds["g19"]


def check_helper(root):
    original, initial = helper_listings(root / "pilot/initial")
    control, final = helper_listings(root / "shape")
    assert original == control
    # MSVC 19.44 x64, this build only. +36 is the free-byte word and
    # +120 is the growth policy. Stop before the in-band take path.
    def reads(code):
        return [i for i, line in enumerate(code[:48]) if "+36]" in line]
    assert reads(control) == [] and len(reads(initial)) == 2
    index, = reads(final)
    assert final[index].startswith("cmp\tDWORD PTR ") and final[index + 1].startswith("jae\t")
    assert index < next(i for i, line in enumerate(final) if "+120]" in line)


def population_pairs(path):
    tables = []
    for run in (path, path / "reverse"):
        typed_density.check(run)
        tables.append({tuple(r[k] for k in ("n", "wave", "mode", "pad", "turn", "tag")): r
                       for r in read(run, "times")})
    a, b = tables
    assert len(a) == 576 and a.keys() == b.keys()
    assert all(int(a[k]["position"]) + int(b[k]["position"]) == 5 for k in a)
    print("population n wave tag, 32 pairs, pair ns old/new, paired % pair/full")
    for n in ("65536", "131072"):
        for old, new in (("prior", "default"), ("bound960", "small"), ("bound4032", "page")):
            for wave in ("0", "2"):
                pairs = [(row, run[(*key[:-1], new)]) for run in tables for key, row in run.items()
                         if key[:2] == (n, wave) and key[-1] == old]
                assert len(pairs) == 32
                times = [median(float(p[i]["pair"]) for p in pairs) for i in range(2)]
                changes = [median(100 * (float(y[k]) / float(x[k]) - 1) for x, y in pairs)
                           for k in ("pair", "full")]
                print(n, wave, new, *(round(v, 3) for v in times + changes))


def check(root):
    prior = root.parent / "g18"
    historical(prior)
    first_fit.check(root)
    nested_trace.check(root, True)
    for r in read(root, "trace"):
        if r["case"] == "default16":
            assert [int(r[k]) for k in ("first", "slow", "undersized")] == [17, 12, 10]
            assert (int(r["lookups"]), int(r["futile"])) == ((3, 1) if r["tag"] == "g19" else (13, 11))
    baseline = root / "before"
    nested_layout.check(baseline, ["g17", "g18"], 10, 9)
    for t in ("g17", "g18"):
        assert read(baseline, t) == read(prior / "layout", t)
    for i, (tags, turns, ms) in enumerate(PILOTS, 1):
        path = root / "pilot" / str(i)
        nested_layout.check(path, tags.split(), turns, ms)
        assert read(path, "g18") == read(baseline, "g18")
    last = root / "pilot/8"
    nested_layout.check(last, "g18 slow simple checked shared full".split(), 7, 5, seed=2134)
    assert read(last, "g18") == read(baseline, "g18")
    initial = root / "pilot/initial"
    nested_layout.check(initial, ["g18", "g19"], 10, 9)
    ordinary_replay(root / "pilot/ordinary")
    variants = "g18 allfirst alllast allempty dir alldir pair basepair rawpair proxy known plain".split()
    nested_layout.check(root / "pilot/9", variants, 6, 4, seed=1690)
    assert read(root / "pilot/9", "g18") == read(baseline, "g18")
    runs = []
    tags = ["g18", "g19"]
    for name, turns, ms, seed in TRIALS:
        run = root / name
        nested_layout.check(run, tags, turns, ms, seed=seed)
        if runs:
            for tag in tags:
                assert read(run, tag) == read(runs[0], tag)
        runs.append(run)
    fine = root / "fine"
    nested_layout.check(fine, tags, 10, 6, offsets=nested_layout.FINE, seed=3261)
    followup = root / "pilot/10"
    nested_layout.check(followup, tags + ["split", "alloc", "single", "singlealloc"], 6, 4, seed=4178)
    for tag in tags:
        assert read(followup, tag) == read(runs[0], tag)
    aligned = root / "alignment"
    nested_layout.check(aligned, ["g18", "g19", "j18", "j19"], 10, 6, seed=9253)
    for tag in tags:
        assert read(aligned, tag) == read(runs[0], tag)
        branch_aligned = read(aligned, "j" + tag[1:])
        assert all(int(row["nested"]) % 32 == 0 for row in branch_aligned)
        assert branch_aligned[0]["object"] != read(aligned, tag)[0]["object"]
    print("Alignment control, stock and /QIntel-jcc-erratum")
    describe([aligned], tags, nested_layout.OFFSETS[1:])
    describe([aligned], ["j18", "j19"], nested_layout.OFFSETS[1:])
    print("Original three-run statistic")
    describe(runs, tags, nested_layout.OFFSETS[1:])
    leave_one_out(runs, tags)
    repeatability(runs, tags)
    by_address(runs, tags, nested_layout.OFFSETS[1:])
    print("Intermediate positions")
    describe([fine], tags, range(16, 512, 32))
    print("All fine positions")
    describe([fine], tags, nested_layout.FINE[1:])
    by_address([fine], tags, nested_layout.FINE[1:])
    repeats = [fine]
    for name, seed in (("fine2", 7321), ("fine3", 8383)):
        run = root / name
        nested_layout.check(run, tags, 6, 5, offsets=nested_layout.FINE, seed=seed)
        for tag in tags:
            assert read(run, tag) == read(fine, tag)
        repeats.append(run)
    print("All three fine runs, intermediate and full position sets")
    describe(repeats, tags, range(16, 512, 32))
    describe(repeats, tags, nested_layout.FINE[1:])
    by_address(repeats, tags, nested_layout.FINE[1:])
    population_pairs(root / "population")
    replay_tails(root / "tails", 2048, ("g18", "g19"))
    hot = root / "ordinary"
    ordinary_replay(hot)

    population = json.loads((root / "population/manifest.json").read_text())
    assert "reverse" not in population
    assert json.loads((root / "population/reverse/manifest.json").read_text()) == {**population, "reverse": True}
    fixed = json.loads((root / "tails/manifest.json").read_text())
    raw = json.loads((hot / "raw.json").read_text())
    assert raw["cpu"] == 6 and raw["ms"] == 18
    ordinary = raw["manifest"]
    headers = ordinary["headers"]
    previous = json.loads((root.parent / "g18/ordinary/raw.json").read_text())["manifest"]
    for tag in ("g17", "g18"):
        assert previous["headers"][tag] == headers[tag]
    assert headers["g18"].keys() == headers["g19"].keys()
    assert {k for k, v in headers["g18"].items() if v != headers["g19"][k]} == {"xbuffer_arena.hpp", "xbuffer_proxy.hpp"}
    nested_shape.check(root / "shape", ordinary, population, nested_trace.CURRENT)
    _, old, current = read(root / "shape", "shape")
    assert old["normalized"] == current["normalized"]
    check_helper(root)
    agreement = read(root / "shape", "agreement")
    assert [(r["tag"], int(r["offset"])) for r in agreement] == [
        (t, n) for t in tags for n in nested_layout.OFFSETS]
    for r in agreement:
        assert r["pilot"] == r["main"] == r["fine"] and len(bytes.fromhex(r["main"])) == 32
        if r["offset"] == "-1":
            assert r["main"] == (old if r["tag"] == "g18" else current)["reference"]
    assert all(r["old_text"] == r["current_text"] for r in read(root / "shape", "population"))
    for tag, role in (("g18", "g9"), ("g19", "next")):
        assert population["headers"][tag] == ordinary["headers"][tag] == fixed["headers"][role]
    for prefix, size in [("", 18), ("skew_", 12)]:
        a = fixed["traces"][prefix + "g9"]
        assert len(a) == size and a == fixed["traces"][prefix + "next"]
    for row in fixed["traces"]["next"]:
        assert row[6:8] == ["0", "0"] and row[10] == "0"

    with (root / "pressure.csv").open(newline="") as fp:
        rows = list(csv.reader(fp))[1:]
    assert len(rows) == 144
    a, b, c = [[r[1:] for r in rows if r[0] == tag] for tag in nested_trace.CURRENT]
    assert len(a) == 48 and a == b == c
    # stable=1 explicitly selects Stable for both ceilings.
    stable_rows = [r for r in b if r[0] == "1"]
    assert len(stable_rows) == 24
    assert all(r[9:11] == ["0", "0"] and r[-2:] == ["0", "0"] for r in stable_rows)
    assert {int(r[5]) for r in stable_rows if r[4] == "1"} == {1038, 1322}
    for mode in ("on", "off"):
        for prefix in ("demand_", "demand_page_", "refusal_"):
            assert read(root, prefix + mode) == read(root.parent / "g18", prefix + mode)
    outcomes = read(root, "verification")
    assert len(outcomes) == 26 and all(row["outcome"] == "pass" for row in outcomes)
    assert outcomes[-1]["case"] == "proxy_no_cache"
    assert outcomes[0]["observed"].endswith("0 tests failed out of 346")
    print("G19 matched operations, layouts, population, growth and tail checks passed")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: check_g19.py G19_RESULTS")
    check(Path(sys.argv[1]))
