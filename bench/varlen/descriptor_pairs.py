"""Windows x64. Pair two immutable mass builds and retain per-wave tails."""
from pathlib import Path
import csv
import json
from statistics import median
import subprocess
import sys

from review_stable import MODES, digest, pin

CASES = [(65536, 0), (65536, 256), (65536, 960), (2048, 0)]
TAGS = ["prior", "revised"]
HEAD = ("turn mode owners limit tag wave create destroy pair full create99 destroy99 trim").split()
OUT = "owners limit phase metric prior_ns revised_ns paired_pct wins pairs".split()


def plan():
    for turn in range(12):
        for n, cap in CASES if turn % 2 else CASES[::-1]:
            for mode in MODES if turn % 2 else MODES[::-1]:
                for tag in TAGS if (turn + (mode == "off")) % 2 else TAGS[::-1]:
                    yield turn, mode, n, cap, tag


def measure(builds, out):
    out.mkdir()
    pin(6)
    for build in builds.values():
        for name, sha in json.loads((build / "manifest.json").read_text()).items():
            assert digest(build / (name + ".exe")) == sha
    with (out / "descriptor_pairs.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(HEAD)
        for key in plan():
            turn, mode, n, cap, tag = key
            exe = builds[tag] / ("g16_" + mode + ".exe")
            raw = subprocess.check_output([exe, str(n), str(cap), "4", "0"], text=True, timeout=60)
            rows = list(csv.reader(raw.splitlines()))
            assert rows[0][:2] == ["start", "256"] and int(rows[0][-1]) == (mode == "off")
            assert rows[-1][0] == "trim"
            full = {int(r[1]): r[3] for r in rows if r[0] == "work"}
            for wave, r in enumerate(v for v in rows if v[0] == "time"):
                assert int(r[-1]) == 72 * n and int(r[1]) == wave
                w.writerow([*key, wave, *r[2:4], round(float(r[2]) + float(r[3]), 4), full[wave],
                            *r[4:6], rows[-1][1]])
            if tag == TAGS[-1] and mode == "off" and cap == 960:
                f.flush()
                print(turn, flush=True)


def check(out, save=False):
    data = {}
    with (out / "descriptor_pairs.csv").open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == HEAD
        for key in plan():
            turn, mode, n, cap, tag = key
            records = []
            for wave in range(4):
                row = next(rows)
                assert row[:6] == list(map(str, [*key, wave]))
                r = {k: float(v) for k, v in zip(HEAD[6:], row[6:], strict=True)}
                assert min(r.values()) > 0 and r["full"] > r["pair"] == round(r["create"] + r["destroy"], 4)
                records.append(r)
            assert len({r["trim"] for r in records}) == 1
            obs = turn, mode
            for phase, sel in (("cold", records[:1]), ("warm", records[1:])):
                for k in HEAD[6:-1]:
                    data[n, cap, phase, k, tag, obs] = median(r[k] for r in sel)
            total = sum(r["full"] for r in records) + records[0]["trim"] / n
            data[n, cap, "all", "incl_trim", tag, obs] = total / len(records)
        assert next(rows, None) is None
    stats = []
    for n, cap in CASES:
        for phase in ("cold", "warm", "all"):
            for metric in (["incl_trim"] if phase == "all" else HEAD[6:-1]):
                x, y = [[data[n, cap, phase, metric, tag, (turn, mode)] for turn in range(12) for mode in MODES]
                        for tag in TAGS]
                change = [100 * (b / a - 1) for a, b in zip(x, y, strict=True)]
                stats.append([n, cap, phase, metric, round(median(x), 3), round(median(y), 3),
                              round(median(change), 3), sum(d < 0 for d in change), len(change)])
    file = out / "descriptor_paired_summary.csv"
    if save:
        with file.open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow(OUT)
            w.writerows(stats)
    with file.open(newline="") as f:
        assert list(csv.reader(f)) == [OUT, *[list(map(str, r)) for r in stats]]
    print("192 descriptor comparison processes, 768 waves and 52 summaries checked")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 4:
        sys.exit("usage: python descriptor_pairs.py PRIOR_BUILD REVISED_BUILD NEW_DIRECTORY")
    out = Path(sys.argv[3])
    measure(dict(zip(TAGS, map(Path, sys.argv[1:3]), strict=True)), out)
    check(out, save=True)
