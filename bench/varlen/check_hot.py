"""Replay the paired G16 cache and growth comparisons without running a benchmark."""
import csv
from itertools import product
from pathlib import Path
from statistics import median
import sys

from mixed_limits import MODES, PATTERNS
from review_stable import PADS


def read(root, name):
    with (root / (name + ".csv")).open(newline="") as f:
        records = list(csv.DictReader(f))
    assert all(None not in row and None not in row.values() for row in records)
    return records


def replay_pairs(root, pilot):
    # The pilot groups all four offsets and also reports its unpadded subset.
    # The fresh test has separate original executables and four relinks.
    if pilot:
        raw, summary = read(root, "swap_pairs"), read(root, "swap_summary")
        patterns, pads, versions = list("01234"), PADS, ("old", "both")
        groups = {"-1": PADS, "0": (0,)}
        fields = "create destroy pair full c99 d99 trim".split()
        digits = 2
    else:
        raw, summary = read(root, "mixed_offsets"), read(root, "mixed_offsets_summary")
        patterns, pads, versions = PATTERNS, (-1, *PADS), ("previous", "current")
        groups = {"original": (-1,), "offsets": PADS}
        fields = "create destroy pair full".split()
        digits = 3
    expected = set(product(range(4), patterns, MODES, pads))
    assert len(raw) == len(expected) * 2
    pairs = {}
    for a, b in zip(raw[::2], raw[1::2], strict=True):
        turn, mode = int(a["turn"]), a["mode"]
        key = turn, a["pattern"], mode, int(a["pad"])
        assert key == (int(b["turn"]), b["pattern"], b["mode"], int(b["pad"]))
        expected.remove(key)
        reverse = (turn + (mode == ("off" if pilot else "on"))) % 2
        assert (a["version"], b["version"]) == (versions[::-1] if reverse else versions)
        for row in (a, b):
            assert abs(float(row["pair"]) - float(row["create"]) - float(row["destroy"])) < 0.0002
            assert float(row["full"]) > float(row["pair"]) > 0
        pairs[key] = (b, a) if reverse else (a, b)
    assert not expected
    totals = {}
    for row in summary:
        group, field = ("pad", "metric") if pilot else ("group", "field")
        totals[row["pattern"], row[group], row[field]] = row
    assert len(totals) == len(summary) == len(patterns) * len(groups) * len(fields)
    for p, g, field in product(patterns, groups, fields):
        row = totals[p, g, field]
        sample = [(float(a[field]), float(b[field])) for (_, pattern, _, pad), (a, b) in pairs.items()
                  if pattern == p and pad in groups[g]]
        pct = [100 * (b / a - 1) for a, b in sample]
        labels = ("ref", "both") if pilot else versions
        for label, values in zip(labels, zip(*sample), strict=True):
            assert round(median(values), digits) == float(row[label])
        assert len(sample) == int(row["n"])
        assert sum(v < 0 for v in pct) == int(row["faster" if pilot else "wins"])
        assert round(median(pct), digits) == float(row["paired_pct"])


def replay_tails(root, batches=1024, tags=("g15", "g16")):
    raw, summary = read(root, "tail_long"), read(root, "tail_long_summary")
    cases = ("even_cold", "even_warm", "skew_cold", "skew_warm")
    stats = "p50 p95 p99 grow_p50 grow_p95 grow_p99".split()
    expected = set(product(range(32), MODES, cases))
    for r in raw:
        turn = int(r["round"])
        expected.remove((turn, r["mode"], r["case"]))
        assert int(r["pad"]) == PADS[(turn // 2 + 2 * (turn % 2)) % 4]
        events = 70 if r["case"].startswith("even") else 68
        assert int(r["n"]) == batches and int(r["growth"]) == batches * events
        for prefix in (t + suffix for t in tags for suffix in ("_", "_grow_")):
            lo, mid, hi = (int(r[prefix + q]) for q in ("p50", "p95", "p99"))
            assert 0 < lo <= mid <= hi
    assert not expected
    expected = set(product(MODES, cases, stats))
    for r in summary:
        stat = r["stat"]
        expected.remove((r["mode"], r["case"], stat))
        samples = [x for x in raw if x["mode"] == r["mode"] and x["case"] == r["case"]]
        for tag in tags:
            assert median(int(x[tag + "_" + stat]) for x in samples) == float(r[tag + "_ns"])
        pct = [100 * (int(x[tags[1] + "_" + stat]) / int(x[tags[0] + "_" + stat]) - 1) for x in samples]
        assert len(samples) == int(r["pairs"]) == 32
        assert sum(v < 0 for v in pct) == int(r["wins"])
        assert round(median(pct), 3) == float(r["paired_pct"])
        for pad in PADS:
            group = [v for v, x in zip(pct, samples, strict=True) if int(x["pad"]) == pad]
            assert len(group) == 8 and round(median(group), 3) == float(r[f"pad{pad}"])
    assert not expected


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_hot.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    replay_pairs(root, True)
    replay_pairs(root, False)
    replay_tails(root)
    print("160 pilot pairs, 160 mixed pairs and 256 growth rows verified")
