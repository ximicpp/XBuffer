"""Verify current G16 controls, independent reset and string workload evidence."""
import csv
from pathlib import Path
import sys

import check_metadata
import control_links
import control_pool
import live_reset
import string_growth

if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_growth_work.py RESULTS_DIRECTORY")
    root = Path(sys.argv[1])
    check_metadata.check_current(root)
    pilot = root / "pilot"
    control_pool.check(pilot)
    for stem in ("widths", "inline"):
        assert len(string_growth.summarize(pilot / (stem + ".csv"))) == 417
    for stem, n in (("skew", 896), ("links", 768), ("lookahead", 336)):
        with (pilot / (stem + ".csv")).open(newline="") as f:
            rows = list(csv.DictReader(f))
            assert len(rows) == n
            if stem == "skew":
                for r in rows:
                    assert r["n"] == "512" and int(r["growth"]) == 512 * (68 if int(r["skew"]) else 70)
            else:
                for r in rows:
                    assert float(r["full"]) > float(r["create"]) + float(r["destroy"]) > 0
    for stem, suite in (("live_reset", live_reset), ("strings", string_growth), ("links", control_links)):
        expected = suite.summarize(root / (stem + ".csv"))
        with (root / (stem + "_summary.csv")).open(newline="") as f:
            assert list(csv.reader(f)) == [list(map(str, r)) for r in expected]
    expected = string_growth.summarize(root / "repeat_strings.csv", rounds=1536)
    with (root / "repeat_strings_summary.csv").open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, r)) for r in expected]
    print("Checked owner, growth, lifetime and length comparisons")
