"""Replay the G18 matched Windows evidence. Use Python 3.11+ with assertions enabled."""
import csv
import json
from pathlib import Path
from statistics import median, pstdev, quantiles
import subprocess
import sys
from tempfile import TemporaryDirectory

import nested_layout
import nested_shape
import nested_trace
import typed_density
from check_hot import read, replay_tails
from check_lengths import operations


def placement_stats(root):
    rows = read(root, "medians")
    for case in ("default16", "room16", "append16"):
        controls = []
        for tag in nested_trace.TAGS:
            values = [float(r[case]) for r in rows if r["tag"] == tag and r["offset"] != "-1"]
            p = quantiles(values, n=10, method="inclusive")
            print(tag, case, "best median worst, full and P90/P10 spread %",
                  *(round(x, 2) for x in (min(values), median(values), max(values),
                                         100 * (max(values) / min(values) - 1), 100 * (p[-1] / p[0] - 1))))
            if tag == "g18":
                for control in controls:
                    ratios = [100 * (a / b - 1) for a, b in zip(values, control, strict=True)]
                    print("  paired positions, wins / median % / worst %",
                          sum(x < 0 for x in ratios), round(median(ratios), 2), round(max(ratios), 2))
            controls.append(values)


def repeat_stats(root):
    runs = [read(root / path, "medians") for path in ("layout", "pilot/layout3", "pilot/layout4")]
    for case in ("default16", "room16", "append16"):
        controls = {}
        for tag in ("g17", "g18"):
            times = [[float(r[case]) for r in run if r["tag"] == tag and r["offset"] != "-1"]
                     for run in runs]
            controls[tag] = times
            across = [median(values) for values in zip(*times, strict=True)]
            print(tag, case, "three-run position stddev ns / spread %",
                  round(pstdev(across), 2), round(100 * (max(across) / min(across) - 1), 2))
        for a, b in zip(controls["g17"], controls["g18"], strict=True):
            ratios = [y / x for x, y in zip(a, b, strict=True)]
            print("  position wins / worst %", sum(v < 1 for v in ratios), round(100 * (max(ratios) - 1), 3))


def screens(pilot):
    for name, count in (("screen1", 10), ("screen2", 8)):
        samples = read(pilot, name)
        data = {(r["mode"], int(r["turn"]), int(r["pad"]), r["tag"]): r for r in samples}
        tags = sorted({r["tag"] for r in samples})
        assert len(tags) == count and len(samples) == len(data) == count * 24
        for mode in ("off", "on"):
            for tag in tags:
                pairs = [(data[mode, t, p, tag], data[mode, t, p, "g16"])
                         for t in range(3) for p in (0, 1, 16, 32)]
                pct = [median(100 * (float(b[k]) / float(a[k]) - 1) for b, a in pairs)
                       for k in ("default16", "room16", "append16", "append1")]
                if mode == "off" and tag in ("g17", "single", "live", "room", "coldroom", "xliveroomstable"):
                    print(name, tag, "vs G16, default / room / tight / one, %", *(round(x, 2) for x in pct))


def check(root):
    screens(root / "pilot")
    nested_trace.check(root)
    nested_layout.check(root / "pilot/layout", ["g16", "g17"], 4, 6)
    for index, tags in [(3, ["g17", "g18", "index", "split", "outline"]),
                        (4, ["g17", "g18", "rare", "lazy", "plain", "common"])]:
        path = root / f"pilot/layout{index}"
        nested_layout.check(path, tags, 6, 5)
        assert read(path, "g17") == read(root / "layout", "g17")
        assert read(path, "g18") == read(root / "layout", "g18")
    nested_layout.check(root / "layout", list(nested_trace.TAGS), 10, 9)
    placement_stats(root / "layout")
    repeat_stats(root)
    typed_density.check(root / "population")
    replay_tails(root / "tails", 2048, ("g17", "g18"))
    replay_tails(root / "tails/repeat", 2048, ("g17", "g18"))
    hot = root / "ordinary"
    with TemporaryDirectory() as temp:
        replay = Path(temp) / "replay"
        driver = Path(__file__).with_name("review_g14.py")
        subprocess.run([sys.executable, "-B", driver, hot, "--g18", "--replay", replay], check=True)
        for name in ("pairs", "summary"):
            assert read(hot, name) == read(replay, name)
    operations(hot, nested_trace.TAGS)

    population = json.loads((root / "population/manifest.json").read_text())
    fixed = json.loads((root / "tails/manifest.json").read_text())
    raw = json.loads((hot / "raw.json").read_text())
    assert raw["cpu"] == 6 and raw["ms"] == 18
    ordinary = raw["manifest"]
    headers = ordinary["headers"]
    previous = json.loads((root.parent / "g17/ordinary/raw.json").read_text())["manifest"]
    for tag in ("g16", "g17"):
        assert previous["headers"][tag] == headers[tag]
    assert headers["g17"].keys() == headers["g18"].keys()
    assert [k for k, v in headers["g17"].items() if v != headers["g18"][k]] == ["xbuffer_proxy.hpp"]
    nested_shape.check(root / "shape", ordinary, population)
    for tag, role in (("g17", "g9"), ("g18", "next")):
        assert population["headers"][tag] == ordinary["headers"][tag] == fixed["headers"][role]
    for prefix, size in [("", 18), ("skew_", 12)]:
        a = fixed["traces"][prefix + "g9"]
        assert len(a) == size and a == fixed["traces"][prefix + "next"]
    for row in fixed["traces"]["next"]:
        assert row[6:8] == ["0", "0"] and row[10] == "0"

    with (root / "pressure.csv").open(newline="") as fp:
        rows = list(csv.reader(fp))[1:]
    assert len(rows) == 144
    a, b, c = [[r[1:] for r in rows if r[0] == tag] for tag in nested_trace.TAGS]
    assert len(a) == 48 and a == b == c
    # stable=1 explicitly selects Stable for both ceilings.
    stable_rows = [r for r in b if r[0] == "1"]
    assert len(stable_rows) == 24
    assert all(r[9:11] == ["0", "0"] and r[-2:] == ["0", "0"] for r in stable_rows)
    assert {int(r[5]) for r in stable_rows if r[4] == "1"} == {1038, 1322}
    for mode in ("on", "off"):
        for prefix in ("demand_", "demand_page_", "refusal_"):
            assert read(root, prefix + mode) == read(root.parent / "g17", prefix + mode)
    outcomes = read(root, "verification")
    assert len(outcomes) == 26 and all(row["outcome"] == "pass" for row in outcomes)
    assert outcomes[-1]["case"] == "proxy_no_cache"
    assert outcomes[0]["observed"].endswith("0 tests failed out of 346")
    print("G18 matched operations, layouts, population, growth and tail checks passed")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: check_g18.py G18_RESULTS")
    check(Path(sys.argv[1]))
