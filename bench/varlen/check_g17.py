"""Recompute the G17 evidence. Python 3.11 or later, assertions enabled."""
import csv
import json
from pathlib import Path
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory

import capacity_sweep
import compare
import typed_density
import typed_outliers
from check_hot import read, replay_tails
from check_lengths import operations


def check_repeat(root, manifest):
    changes = {case: [] for case in ("default16", "room16", "append16", "reserve2048")}
    for pad in (0, 1, 16, 32):
        trial = json.loads((root / "pilot/repeat" / f"pad{pad}.json").read_text())
        assert trial["cpu"] == 6 and trial["ms"] == 35 and len(trial["samples"]) == 8
        assert trial["sha256"] == [manifest["images"][f"default_common_{v}_off_{pad}.exe"][0]
                                   for v in ("g16", "g17")]
        for a, b in trial["samples"]:
            for sample in (a, b):
                assert compare.signature(sample) == (1, manifest["work"]["common"])
                assert min(x[0] for x in sample["timings"].values()) >= 35_000_000
            for case in changes:
                changes[case].append(100 * (compare.ns(b, case) / compare.ns(a, case) - 1))
    print("Longer paired repeat (%)", {k: round(median(v), 2) for k, v in changes.items()})


def check(root):
    capacity_sweep.check(root / "sweep")
    typed_density.check(root / "population")
    typed_outliers.check(root / "outliers")
    replay_tails(root / "tails", 2048, ("g16", "g17"))
    hot = root / "ordinary"
    with TemporaryDirectory() as temp:
        replay = Path(temp) / "replay"
        driver = Path(__file__).with_name("review_g14.py")
        subprocess.run([sys.executable, "-B", driver, hot, "--g17", "--replay", replay], check=True)
        for name in ("pairs", "summary"):
            assert read(hot, name) == read(replay, name)
    operations(hot, ("g15", "g16", "g17"))

    population = json.loads((root / "population/manifest.json").read_text())
    fixed = json.loads((root / "tails/manifest.json").read_text())
    ordinary = json.loads((hot / "raw.json").read_text())["manifest"]
    check_repeat(root, ordinary)
    for tag, role in (("g16", "g9"), ("g17", "next")):
        assert population["headers"][tag] == ordinary["headers"][tag] == fixed["headers"][role]
    for prefix, size in [("", 18), ("skew_", 12)]:
        a = fixed["traces"][prefix + "g9"]
        assert len(a) == size and a == fixed["traces"][prefix + "next"]
    for row in fixed["traces"]["next"]:
        assert row[6:8] == ["0", "0"] and row[10] == "0"

    with (root / "pressure.csv").open(newline="") as fp:
        rows = list(csv.reader(fp))[1:]
    assert len(rows) == 144
    a, b = [[r[1:] for r in rows if r[0] == tag] for tag in ("g16", "g17")]
    assert len(a) == 48 and a == b
    # stable=0 is the legacy Explicit comparison with automatic layout changes.
    stable_rows = [r for r in b if r[0] == "1"]
    assert len(stable_rows) == 24
    assert all(r[9:11] == ["0", "0"] and r[-2:] == ["0", "0"] for r in stable_rows)
    assert {int(r[5]) for r in stable_rows if r[4] == "1"} == {1038, 1322}
    for mode in ("on", "off"):
        assert read(root, "demand_" + mode) == read(root.parent / "g16x", "demand_" + mode)
        assert read(root, "refusal_" + mode) == read(root.parent / "g16x", "refusal_" + mode)
        page = [(r["case"], int(r["parameter"]), int(r["owners"]))
                for r in read(root, "demand_page_" + mode)]
        for i in range(6):
            maximum = 2049 if i else 4097
            assert page[i][:2] == ("refusal", i) and maximum - 15 <= page[i][2] <= maximum
        assert page[6:] == [("workers", 8, 4104)] * 5 + [("handoff", 2, 4096)]
    outcomes = read(root, "verification")
    assert len(outcomes) == 28 and all(row["outcome"] == "pass" for row in outcomes)
    assert outcomes[:26] == read(root.parent / "g16x", "verification")
    assert [r["case"] for r in outcomes[26:]] == ["access", "growth"]
    print("G17 population, outliers, ordinary operations, growth and tail checks passed")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: check_g17.py G17_RESULTS")
    check(Path(sys.argv[1]))
