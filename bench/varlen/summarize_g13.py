"""Verify paired G13 raw results and report both default placement and layout spread."""

import argparse
import csv
import itertools
import json
from pathlib import Path
from statistics import median

import compare
from review_stable import MODES, PADS

TAGS = ("g11", "g12", "g13")
CASES = {
    "varlen": ("reserve2048", "vec2048", "wire"),
    "integers": ("reuse64", "reuse512", "reuse2048", "alternate", "reserve_only"),
    "stable": ("reserved", "cross", "interleave", "lifetime"),
}


def read(slots, stable):
    samples = {}
    for path in (slots, stable):
        raw = json.loads((path / "raw.json").read_text())
        meta = raw["manifest"]
        assert len(raw["records"]) == 288
        if path == slots:
            cpu = raw["cpu"]
        else:
            assert cpu == raw["cpu"]
            for prefix in ("", "skew_"):
                a, b, c = (meta["traces"][prefix + tag] for tag in TAGS)
                assert a == b == c
        for i, pad, mode, suite, tag, r in raw["records"]:
            assert pad == PADS[i % 4] and mode in MODES and tag in TAGS
            if suite == "skew":
                continue
            if suite == "stable":
                assert r[0] == ["exceptions", str(int(mode == "on"))]
                values = {row[1]: float(row[2]) for row in r if row[0] == "time"}
                assert len(values) == 13
            else:
                assert list(compare.signature(r)) == meta["probes"][suite + "_" + mode][:2]
                assert len(r["timings"]) == (23 if suite == "varlen" else 5)
                values = {case: compare.ns(r, case) for case in CASES[suite]}
            for case in CASES[suite]:
                group = samples.setdefault((mode, case), {}).setdefault(i, {})
                assert tag not in group and values[case] > 0
                group[tag] = values[case]
    assert len(samples) == len(MODES) * sum(map(len, CASES.values()))
    return samples


def change(values, ref):
    return median(100 * (x / y - 1) for x, y in zip(values, ref, strict=True))


def report(slots, stable, out):
    samples = read(slots, stable)
    out.mkdir()
    with (out / "pairs.csv").open("w", newline="") as raw, (out / "spread.csv").open("w", newline="") as data:
        pairs = csv.writer(raw, lineterminator="\n")
        summary = csv.writer(data, lineterminator="\n")
        pairs.writerow("mode case round pad order g11_ns g12_ns g13_ns".split())
        summary.writerow("mode case tag pad0_ns pad1_ns pad16_ns pad32_ns median_ns worst_ns spread_pct "
                         "pad0_vs_g11_pct pad0_vs_g12_pct all_vs_g11_pct all_vs_g12_pct wins_vs_g12 ties pairs".split())
        for key, runs in sorted(samples.items()):
            assert sorted(runs) == list(range(24))
            for index in range(4):
                orders = {tuple(runs[i]) for i in range(index, 24, 4)}
                assert orders == set(itertools.permutations(TAGS))
            for i, r in sorted(runs.items()):
                pairs.writerow([*key, i, PADS[i % 4], "-".join(r), *(round(r[t], 7) for t in TAGS)])
            series = [[runs[i][tag] for i in range(24)] for tag in TAGS]
            a, b, _ = series
            for tag, v in zip(TAGS, series, strict=True):
                med = [median(v[j::4]) for j in range(4)]
                stats = [*med, median(v), max(med), 100 * (max(med) / min(med) - 1),
                         change(v[::4], a[::4]), change(v[::4], b[::4]), change(v, a), change(v, b)]
                summary.writerow([*key, tag, *(round(x, 4) for x in stats),
                                  sum(x < y for x, y in zip(v, b)), sum(x == y for x, y in zip(v, b)), len(v)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("slots", "stable", "out"):
        parser.add_argument(arg, type=Path)
    if not __debug__:
        parser.error("enable assertions")
    options = parser.parse_args()
    report(options.slots, options.stable, options.out)
