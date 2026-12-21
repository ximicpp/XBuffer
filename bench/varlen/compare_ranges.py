"""Pair the grouped and the wider-range G16 builds without recompiling."""
import csv
import json
from pathlib import Path
from statistics import median
import subprocess
import sys

from mass import MODES, digest, pin

if __name__ != "__main__" or len(sys.argv) != 4 or not __debug__:
    sys.exit("usage: python compare_ranges.py GROUPED_BUILD RANGE_BUILD NEW_DIRECTORY")
builds = {name: Path(path).resolve() for name, path in zip(("grouped", "range"), sys.argv[1:3], strict=True)}
out = Path(sys.argv[3]).resolve()
out.mkdir()
pin(6)
for root in builds.values():
    for name, sha in json.loads((root / "manifest.json").read_text()).items():
        assert digest(root / (name + ".exe")) == sha
groups = {}
with (out / "revisions.csv").open("w", newline="") as f:
    w = csv.writer(f, lineterminator="\n")
    w.writerow("turn mode first limit cycle phase grouped_ns range_ns paired_pct".split())
    for turn in range(12):
        for limit in (0, 960, 4033):
            for mode in (MODES if turn % 2 else MODES[::-1]):
                order = list(builds)
                if (turn + (mode == "off")) % 2:
                    order.reverse()
                samples = {}
                for key in order:
                    exe = builds[key] / f"g16_{mode}.exe"
                    data = subprocess.check_output([exe, "65536", str(limit), "3", "0"], text=True)
                    s = samples[key] = {}
                    for r in csv.reader(data.splitlines()):
                        if r[0] == "time":
                            assert int(r[-1]) == 65536 * 72
                            a, b = map(float, r[2:4])
                            s[r[1], "create"] = a
                            s[r[1], "destroy"] = b
                            s[r[1], "pair"] = a + b
                        if r[0] == "work":
                            s[r[1], "full"] = float(r[3])
                    assert len(s) == 12
                for k, old in samples["grouped"].items():
                    new = samples["range"][k]
                    pct = 100 * (new / old - 1)
                    w.writerow([turn, mode, order[0], limit, *k, old, new, pct])
                    groups.setdefault((limit, *k), []).append((old, new, pct))
        f.flush()
        print(turn, flush=True)
with (out / "revisions_summary.csv").open("w", newline="") as f:
    w = csv.writer(f, lineterminator="\n")
    w.writerow("limit cycle phase grouped_ns range_ns paired_pct faster samples".split())
    for k, values in groups.items():
        assert len(values) == 24
        w.writerow([*k, *(round(median(c), 3) for c in zip(*values)),
                    sum(p < 0 for _, _, p in values), len(values)])
