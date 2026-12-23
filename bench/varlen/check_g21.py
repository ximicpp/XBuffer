"""Recompute G21 comparisons and check the original G20 controls, traces and schedules."""
import json
from pathlib import Path
from statistics import median
import sys

from check_hot import read, replay_tails
from check_g19 import describe, ordinary_replay, population_pairs, positions, stats
from check_g20 import CASES, decompose
import nested_factor
import nested_init
import nested_layout as layout
import nested_match
import nested_proxy
import nested_shape
from nested_trace import G21, check as check_trace
import proxy_alternate
import proxy_context
import proxy_decision
import proxy_population
import proxy_pair
import proxy_repeat
import proxy_restore
import proxy_shift

TAGS = list(G21[1:])
PILOTS = ("g20 split bound simple ctor typed fast", "g20 ptr flip bump fresh both combo cold",
          "g20 flip fliplen single split branch flipsplit tiny", "g20 cached head plain flip fbase order reverse",
          "g20 grow delta base normal first cached direct", "g20 branch direct known verified key fb base",
          "g20 verified vpost ppost vlength plength vfast pfast",
          "g20 vfast empty head inline short live small cold bound",
          "g20 vfast single natural built both owner head")
REGULAR = [("main", 8, 6, 5011), ("second", 6, 5, 5012), ("third", 6, 5, 5013)]
DENSE = [("fine", 8, 6, 5031), ("fine2", 6, 5, 5032), ("fine3", 6, 5, 5033)]


def controls(root, prior):
    old = json.loads((prior / "ordinary/raw.json").read_text())["manifest"]
    nested_proxy.check(root / "original.csv", old)
    layout.check(root / "original", list(G21[:2]), 6, 5, offsets=layout.FINE, seed=2100)
    for t in G21[:2]:
        assert read(root / "original", t) == read(prior / "fine", t)
    describe([root / "original"], list(G21[:2]), layout.FINE[1:], CASES)
    proxy_context.check(root / "context.csv")
    proxy_shift.check(root / "shift")
    proxy_restore.check(root / "restore")
    for i, tags in enumerate(PILOTS, 1):
        folder = root / "pilot" / ("d" + str(i))
        layout.check(folder, tags.split(), 5, 3, offsets=layout.FINE, seed=2110 + i)
        assert read(folder, "g20") == read(prior / "fine", "g20")
    for i in (1, 2, 3, 4):
        data, checks = {}, {}
        for r in read(root / "pilot", "h" + str(i)):
            ns, reps, batch, gold = (int(r[k]) for k in ("elapsed", "reps", "batch", "check"))
            assert ns >= 4000000 and reps > 0 and batch > 0
            assert checks.setdefault(r["case"], (batch, gold)) == (batch, gold)
            k = r["mode"], r["case"], r["tag"]
            p = int(r["turn"]), int(r["pad"])
            assert p not in data.setdefault(k, {})
            data[k][p] = ns / reps / batch
        assert len(checks) == 21 and len(data) == 2 * 21 * (9 if i <= 2 else 15)
        for (mode, case, tag), table in data.items():
            assert table.keys() == {(t, p) for t in range(4) for p in proxy_repeat.PADS}
            if case == "hot_proxy":
                print(i, mode, tag, "pilot %", round(median(
                    100 * (v / data[mode, case, "g20"][k] - 1) for k, v in table.items()), 2))


def population_screen(root, name):
    folder = root / "pilot" / name
    tags = ("g20 vfast compact matched found simple verify always first direct single built force"
            if name == "s1" else PILOTS[-1]).split()
    pads = proxy_repeat.PADS
    modes = ("off", "on")
    expected = [(t, m) for t in tags for m in modes]
    assert [(r["tag"], r["mode"]) for r in read(folder, "pos")] == expected
    samples, hot, work = {}, {}, {}
    for row in read(folder, "mass"):
        key = row["tag"], row["mode"], int(row["pad"]), int(row["turn"]), int(row["wave"])
        assert key not in samples and int(row["used"]) == 65536 * 72
        create, destroy, full = (float(row[k]) for k in ("create", "destroy", "full"))
        assert 0 < create < create + destroy < full
        samples[key] = create + destroy
    assert set(samples) == {(t, m, p, i, w) for t, m in expected for p in pads for i in (0, 2) for w in range(3)}
    for r in read(folder, "hot"):
        k = r["tag"], r["mode"], int(r["pad"]), int(r["turn"]), r["case"]
        elapsed, reps, batch, check = (int(r[col]) for col in ("elapsed", "reps", "batch", "check"))
        assert k not in hot and elapsed >= 4000000 and min(reps, batch) > 0
        assert work.setdefault(k[-1], (batch, check)) == (batch, check)
        hot[k] = elapsed / reps / batch
    assert len(work) == 21 and set(hot) == {
        (t, m, p, i, c) for t, m in expected for p in pads for i in range(3) for c in work}
    for tag, mode in expected:
        def pct(data, last, turns):
            return round(median(100 * (data[tag, mode, pad, turn, last] /
                                       data["g20", mode, pad, turn, last] - 1)
                                for pad in pads for turn in turns), 2)
        print(tag, mode, "warm pair / proxy %", pct(samples, 2, (0, 2)), pct(hot, "hot_proxy", range(3)))


def first_attempt(base):
    # Superseded after the complete operation suite caught large string
    # and pre-reserved record costs. Only completed schedules are replayed.
    root = base / "first"
    ordinary_replay(root / "ordinary", G21)
    proxy_repeat.check(root / "proxy.csv", json.loads((root / "ordinary/raw.json").read_text())["manifest"])
    nested_factor.check(root / "factor")
    for tag in TAGS:
        assert read(root / "fine", tag) == read(root / "fine2", tag)
    check_trace(root / "trace", True, G21)
    rows = read(root / "shape", "agreement")
    for entry, (t, n) in zip(rows, ((t, n) for t in TAGS for n in layout.FINE), strict=True):
        assert entry["tag"] == t and int(entry["offset"]) == n and entry["screen"] == entry["dense"]
    for name, turns, ms, seed in (REGULAR[0], DENSE[0], DENSE[1]):
        layout.check(root / name, TAGS, turns, ms, offsets=layout.OFFSETS if name == "main" else layout.FINE, seed=seed)


def drift(runs, case, offsets):
    for tag in TAGS:
        normalized, pooled = [], {n: [] for n in offsets}
        for run in runs:
            turns = {}
            for row in read(run, "samples"):
                if row["tag"] != tag or row["case"] != case or row["offset"] == "-1":
                    continue
                ns = int(row["elapsed"]) / int(row["reps"]) / int(row["batch"])
                n = int(row["offset"])
                turns.setdefault(row["turn"], {})[n] = ns
                pooled[n].append(ns)
            normalized.append([median(v[n] / median(v.values()) for v in turns.values()) for n in offsets])
        values = [median(x) for x in zip(*normalized, strict=True)]
        print(case, tag, "turn-centered spread %", round(stats(values)[4], 3), "equal turn weight %",
              round(stats([median(v) for v in pooled.values()])[4], 3))


def placements(root):
    nested_factor.check(root / "factor")
    nested_match.check(root / "matched")
    assert read(root / "matched", "g20") == read(root / "fine", "g20")
    repeat = root / "repeat"
    layout.check(root / "regular", TAGS, 8, 6, offsets=layout.OFFSETS, seed=5011)
    layout.check(repeat, TAGS, 8, 6, offsets=layout.FINE, seed=5031)
    for t in TAGS:
        assert read(repeat, t) == read(root / "fine", t)
        assert read(root / "regular", t) == read(root / "main", t)
    for run in (root, repeat):
        activity = read(run, "activity")
        assert activity[-1]["after"] == "end"
        for phase in dict.fromkeys(r["phase"] for r in activity):
            load = [float(r["cpu_pct"]) for r in activity if r["phase"] == phase]
            print(phase, "machine load median / peak", median(load), max(load))
    for schedules, grid in ((REGULAR, layout.OFFSETS), (DENSE, layout.FINE)):
        runs = []
        for name, turns, ms, seed in schedules:
            run = root / name
            layout.check(run, TAGS, turns, ms, offsets=grid, seed=seed)
            if runs:
                for t in TAGS:
                    assert read(run, t) == read(runs[0], t)
            runs.append(run)
        print("Three schedules,", len(grid) - 1, "positions")
        describe(runs, TAGS, grid[1:], CASES + ("append16", "append200", "reserve2048"))
        for case in CASES:
            decompose(runs, TAGS, case, grid[1:])
            drift(runs, case, grid[1:])
            for t in TAGS:
                print(case, t, "spreads by schedule", *(round(stats(positions([r], t, case, grid[1:]))[4], 3)
                                                       for r in runs))
    print("Same initial schedules rerun after machine load spikes")
    describe([root / "regular", root / "second", root / "third"], TAGS, layout.OFFSETS[1:], CASES)
    refreshed = [repeat, root / "fine2", root / "fine3"]
    describe(refreshed, TAGS, layout.FINE[1:], CASES + ("append16", "append200", "reserve2048"))
    for case in CASES:
        decompose(refreshed, TAGS, case, layout.FINE[1:])
        drift(refreshed, case, layout.FINE[1:])
    print("Shift the caller with helpers")
    group = root / "group"
    layout.check(group, TAGS, 6, 4, offsets=layout.FINE, seed=5201, group=True)
    describe([group], TAGS, layout.FINE[1:], CASES)


def holdout(root):
    final = root / "holdout"
    tags = ["g20", "owner", "both"]
    layout.check(final, tags, 7, 6, offsets=layout.FINE, seed=5381)
    for tag in tags:
        assert read(final, tag) == read(root / "pilot/d9", tag)
    for tag in tags[1:]:
        describe([final], ["g20", tag], layout.FINE[1:], CASES)
    ordinary = json.loads((root / "ordinary/raw.json").read_text())["manifest"]
    proxy_alternate.check(root / "alternate", ordinary)
    replay_tails(root / "repeat/tails", 2048, tuple(TAGS))


def factories(root):
    manifests = {p: json.loads((p / "population/manifest.json").read_text())["images"]
                 for p in (root, root / "trial")}
    rows = {}
    for r in read(root / "shape", "factory"):
        tag, mode, key = r["tag"], r["mode"], r["key"]
        assert tag in ("g20", "trial", "g21") and mode in ("off", "on")
        manifest = manifests[root if tag == "g21" else root / "trial"]
        label = "prior" if tag == "g20" else "default"
        assert r["image"] == manifest[f"mass_{label}_{mode}_0.exe"][0]
        assert int(r["offset"]) > 0 and int(r["count"]) > 0 and len(bytes.fromhex(r["normalized"])) == 32
        assert (tag, mode, key) not in rows
        rows[tag, mode, key] = r
    for mode in ("off", "on"):
        for k in ("factory", "stable", "caller"):
            a, b = (rows[t, mode, k] for t in ("g20", "trial"))
            assert int(b["offset"]) - int(a["offset"]) == (80 if k == "caller" else 176)
            assert (a["normalized"] == b["normalized"]) == (k != "caller")
        print(mode, "creation calls in selected owner driver", rows["g21", mode, "caller"]["creation_calls"])


def regressions(root, prior, final=False):
    nested_init.check(root, TAGS)
    check_trace(root, True, G21)
    rows = read(root, "trace")
    for tag in G21[:2]:
        assert [r for r in rows if r["tag"] == tag] == [r for r in read(prior, "trace") if r["tag"] == tag]
    for r in rows:
        if r["tag"] == "g21":
            assert r["undersized"] == "0"
    ordinary_replay(root / "ordinary", G21)
    population_pairs(root / "population")
    replay_tails(root / "tails", 2048, tuple(TAGS))
    raw = json.loads((root / "ordinary/raw.json").read_text())
    assert raw["ms"] == 18 and raw["cpu"] == 6
    ordinary = raw["manifest"]
    repeated = root / "repeat" / "ordinary"
    ordinary_replay(repeated, G21)
    extra = json.loads((repeated / "raw.json").read_text())
    assert extra["ms"] == 18 and extra["cpu"] == 6 and extra["manifest"] == ordinary
    for a, b in zip(read(root / "ordinary", "summary"), read(repeated, "summary"), strict=True):
        keys = ("mode", "suite", "case", "baseline")
        assert all(a[k] == b[k] for k in keys)
        if a["baseline"] == "g20":
            print(a["mode"], a["case"], "paired % in two runs", a["paired_pct"], b["paired_pct"])
    proxy_repeat.check(root / "proxy.csv", ordinary)
    population = json.loads((root / "population/manifest.json").read_text())
    assert "reverse" not in population
    assert json.loads((root / "population/reverse/manifest.json").read_text()) == {**population, "reverse": True}
    fixed = json.loads((root / "tails/manifest.json").read_text())
    nested_shape.check(root / "shape", ordinary, population, G21, fixed)
    agreement = read(root / "shape", "agreement")
    references = {r["tag"]: r["reference"] for r in read(root / "shape", "shape")}
    expected = ((t, n) for t in TAGS for n in layout.FINE)
    for r, (tag, n) in zip(agreement, expected, strict=True):
        assert r["tag"] == tag and int(r["offset"]) == n
        assert len(bytes.fromhex(r["dense"])) == 32
        assert r["screen"] == ("" if final and tag == "g21" and n != -1 else r["dense"])
        assert r["regular"] == (r["dense"] if n in layout.OFFSETS else "")
        if n == -1:
            assert r["dense"] == references[tag]
    headers = ordinary["headers"]
    previous = json.loads((prior / "ordinary/raw.json").read_text())["manifest"]["headers"]
    for t in G21[:2]:
        assert headers[t] == previous[t]
    for t, role in zip(TAGS, ("g9", "next"), strict=True):
        assert population["headers"][t] == headers[t] == fixed["headers"][role]
    assert headers["g20"].keys() == headers["g21"].keys()
    assert {k for k, h in headers["g20"].items() if h != headers["g21"][k]} == {
        "xbuffer_buffer.hpp", "xbuffer_proxy.hpp"}
    for prefix in ("", "skew_"):
        assert fixed["traces"][prefix + "g9"] == fixed["traces"][prefix + "next"]
    pressure = read(root, "pressure")
    oracle = [r for r in read(prior, "pressure") if r["tag"] == "g20"]
    assert len(pressure) == 144 and len(oracle) == 48
    for t in G21:
        assert [dict(r, tag=t) for r in oracle] == [r for r in pressure if r["tag"] == t]
    for mode in ("on", "off"):
        for prefix in ("demand_", "demand_page_", "refusal_"):
            assert read(root, prefix + mode) == read(prior, prefix + mode)
    checks = read(root, "verification")
    assert len(checks) == 27 and all(r["outcome"] == "pass" for r in checks)
    assert checks[0]["observed"].endswith("0 tests failed out of 346")


def last_screen(root):
    tags = "g20 both free call append autoappend chars".split()
    layout.check(root / "pilot/d10", tags, 5, 3, offsets=layout.FINE, seed=2120)
    for tag in tags[:2]:
        assert read(root / "pilot/d10", tag) == read(root / "pilot/d9", tag)
    # Letting MSVC decide whether to inline emplace_back gave an
    # independent build with identical code. Preserve it as a noise control.
    pilot = root / "pilot/d10"
    code = {}
    entries = iter(read(pilot, "code"))
    for tag in ("both", "autoappend"):
        for image in read(pilot, tag):
            r = next(entries)
            assert (r["tag"], r["offset"], r["image"]) == (tag, image["offset"], image["image"])
            assert len(bytes.fromhex(r["text"])) == 32
            assert code.setdefault(r["offset"], r["text"]) == r["text"]
    assert next(entries, None) is None and len(code) == len(layout.FINE)
    for case in CASES:
        a, b = (positions([pilot], t, case, layout.FINE[1:]) for t in ("both", "autoappend"))
        print(case, "same code spread % / median absolute site difference %",
              *(round(x, 3) for x in (stats(a)[4], stats(b)[4], median(
                  abs(100 * (x / y - 1)) for x, y in zip(a, b, strict=True)))))
    tags = "g20 g21 live local step stale current refresh".split()
    data, work = {}, {}
    for r in read(root / "pilot/integers", "samples"):
        key = (r["tag"], r["mode"], r["suite"], r["case"], int(r["turn"]), int(r["pad"]))
        elapsed, reps, batch, gold = (int(r[k]) for k in ("elapsed", "reps", "batch", "check"))
        assert elapsed >= 5000000 and min(reps, batch) > 0 and key not in data
        assert work.setdefault(key[2:4], (batch, gold)) == (batch, gold)
        data[key] = elapsed / reps / batch
    assert len(work) == 26 and set(data) == {
        (t, m, suite, case, i, p) for t in tags for m in ("on", "off") for suite, case in work
        for i in range(5) for p in proxy_repeat.PADS}
    for mode in ("on", "off"):
        for t in tags:
            print(t, mode, "alternate / reserve / wire %", *(round(median(
                100 * (data[t, mode, suite, case, i, p] / data["g20", mode, suite, case, i, p] - 1)
                for i in range(5) for p in proxy_repeat.PADS), 3)
                for suite, case in (("integers", "alternate"), ("common", "reserve2048"), ("common", "wire"))))


def vector_sites(final, ordinary):
    # The 33 shifted nested callers share one position for vector_case.
    # This is a repeated observation of one integer layout per build.
    links = iter(read(final / "shape", "vectors"))
    for tag in TAGS:
        dense = {int(r["offset"]): r["image"] for r in read(final / "fine", tag)}
        common = {n: ordinary["images"][f"default_common_{tag}_off_{n}.exe"][0] for n in proxy_repeat.PADS}
        sites = {}
        for suite, images in (("fine", dense), ("common", common)):
            for n, image in images.items():
                r = next(links)
                assert (r["tag"], r["suite"], int(r["pad"]), r["image"]) == (tag, suite, n, image)
                assert len(bytes.fromhex(r["span"])) == 32
                sites[suite, n] = int(r["start"]), int(r["size"]), r["span"]
        assert sites["common", 0] == sites["fine", -1]
        assert len({sites["fine", n] for n in layout.FINE[1:]}) == 1
        assert sites["fine", 0][0] - sites["fine", -1][0] == layout.GAP
        assert len({sites["common", n][0] for n in common}) == len(common)
        print(tag, "vector_case positions, dense then whole program", sites["fine", 0][0],
              *(sites["common", n][0] for n in common))
    assert next(links, None) is None


def compare_links(root, final):
    links = iter(read(final / "shape", "linked"))
    previous = {}
    for label, build in (("third", root), ("final", final)):
        agreement = {(r["tag"], r["offset"]): r["dense"] for r in read(build / "shape", "agreement")}
        for tag in TAGS:
            identical = 0
            for site in read(build / "fine", tag):
                h = next(links)
                key = tag, site["offset"]
                assert (h["build"], h["tag"], h["offset"]) == (label, *key)
                assert h["image"] == site["image"] and h["text"] == agreement[key]
                assert len(bytes.fromhex(h["nested"])) == 32
                info = site["nested"], site["size"], h["nested"]
                identical += previous.setdefault(key, info) == info
            if label == "final":
                print(tag, "unchanged caller bytes and address relative to third", identical, "/", len(layout.FINE))
                assert identical == len(layout.FINE)
    assert next(links, None) is None


def emplace_screens(root):
    previous = root / "final/fine"
    for name, seed, refs, variants in (
            ("d11", 2121, 2, "g20 g21 index early plain resolve first fast single separate"),
            ("d12", 2122, 4, "g20 g21 fast single split check choose inline simple root")):
        pilot = root / "pilot" / name
        tags = variants.split()
        layout.check(pilot, tags, 5, 3, offsets=layout.FINE, seed=seed)
        for tag in tags[:refs]:
            assert read(pilot, tag) == read(previous, tag)
        for tag in tags:
            for case in CASES:
                metrics = stats(positions([pilot], tag, case, layout.FINE[1:]))
                print(name, tag, case, "median / max / spread / SD / P90:P10 minus 1",
                      *(round(v, 2) for v in metrics[1:3] + metrics[4:]))
        previous = pilot


def revised(root, prior, *, emplace=False):
    final = root / ("emplace" if emplace else "final")
    previous_run = root / "final" if emplace else root
    placements(final)
    regressions(final, prior, final=not emplace)
    ordinary = json.loads((final / "ordinary/raw.json").read_text())["manifest"]
    pop = final / "population"
    proxy_pair.check(pop / "adjacent.csv", json.loads((pop / "manifest.json").read_text()))
    vector_sites(final, ordinary)
    if emplace:
        prior_text = {(r["suite"], r["name"]): r["text"] for r in read(previous_run / "shape", "controls")}
        for row in read(final / "shape", "controls"):
            assert row["old_text"] == prior_text.pop((row["suite"], row["name"]))
        assert not prior_text
    else:
        compare_links(root, final)
        proxy_alternate.check(final / "alternate", ordinary)
    earlier = json.loads((previous_run / "ordinary/raw.json").read_text())["manifest"]
    if emplace:
        proxy_decision.check(final / "decision.csv", earlier, ordinary)
    previous = earlier["headers"]["g21"]
    assert {k for k, h in previous.items() if ordinary["headers"]["g21"][k] != h} == {"xbuffer_proxy.hpp"}
    for label in ("pressure", "trace", "init"):
        assert read(final, label) == read(root, label)
    for suite in ("images", "typed", "fixed"):
        pairs = [r for r in read(final / "shape", "controls") if r["suite"] == suite]
        assert pairs and len({r["name"] for r in pairs}) == len(pairs)
        for row in pairs:
            for k in ("old_text", "text"):
                assert len(bytes.fromhex(row[k])) == 32
        print(suite, "unchanged code sections", sum(r["old_text"] == r["text"] for r in pairs), "/", len(pairs))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: check_g21.py G21_RESULTS")
    folder = Path(sys.argv[1])
    before = folder.parent / "g20/final"
    controls(folder, before)
    first_attempt(folder)
    print("Second attempt")
    placements(folder / "trial")
    regressions(folder / "trial", before)
    population_screen(folder, "s1")
    population_screen(folder, "s2")
    proxy_population.check(folder / "relink")
    proxy_population.check(folder / "aligned", True)
    factories(folder)
    print("Third candidate")
    placements(folder)
    regressions(folder, before)
    holdout(folder)
    print("Revised length check")
    last_screen(folder)
    revised(folder, before)
    emplace_screens(folder)
    print("Shared emplace path")
    revised(folder, before, emplace=True)
    print("G21 replay passed")
