"""Targeted AB/BA replay of cold and steady costs using density.py binaries."""
import csv
import json
from pathlib import Path
from statistics import median
import subprocess
import sys

from mass import MODES, digest, pin

slots = sys.argv[3:] == ["--slots"]
if __name__ != "__main__" or (len(sys.argv) != 3 and not slots) or not __debug__:
    sys.exit("usage: python repeat_density.py MASS_BUILD NEW_DIRECTORY [--slots]")
build, out = map(lambda p: Path(p).resolve(), sys.argv[1:3])
cases = [(0, "g14"), (256, "g14")] if slots else [(0, "g15"), (960, "g14")]
out.mkdir()
pin(6)
for name, sha in json.loads((build / "manifest.json").read_text()).items():
    assert sha == digest(build / (name + ".exe"))
groups = {}
with (out / "repeat.csv").open("w", newline="") as f:
    w = csv.writer(f, lineterminator="\n")
    w.writerow("limit mode turn order cycle phase baseline baseline_ns g16_ns paired_pct".split())
    for turn in range(12):
        for cap, old in cases:
            for mode in (MODES if turn % 2 else MODES[::-1]):
                tags = (old, "g16") if (turn + int(mode == "off")) % 2 else ("g16", old)
                data = {}
                for tag in tags:
                    exe = build / f"{tag}_{mode}.exe"
                    result = subprocess.check_output([exe, "65536", str(cap), "3", "0"], text=True)
                    sample = data[tag] = {}
                    for row in csv.reader(result.splitlines()):
                        if row[0] == "time":
                            assert int(row[-1]) == 65536 * 72
                            a, b = map(float, row[2:4])
                            sample[row[1], "create"] = a
                            sample[row[1], "destroy"] = b
                            sample[row[1], "pair"] = a + b
                        if row[0] == "work":
                            sample[row[1], "total"] = float(row[3])
                    assert len(sample) == 12
                for key, ref in data[old].items():
                    value = data["g16"][key]
                    pct = 100 * (value / ref - 1)
                    w.writerow([cap, mode, turn, "-".join(tags), *key, old, ref, value, pct])
                    groups.setdefault((cap, *key, old), []).append((ref, value, pct))
        f.flush()
        print(turn, flush=True)
with (out / "repeat_summary.csv").open("w", newline="") as f:
    w = csv.writer(f, lineterminator="\n")
    w.writerow("limit cycle phase baseline ref_ns g16_ns paired_pct q1_pct q3_pct faster pairs".split())
    for key, observations in groups.items():
        refs, values, ratios = zip(*observations)
        assert len(ratios) == 24
        low, high = sorted(ratios)[:12], sorted(ratios)[12:]
        w.writerow([*key, *(round(median(column), 3) for column in (refs, values, ratios, low, high)),
                    sum(x < 0 for x in ratios), len(ratios)])
