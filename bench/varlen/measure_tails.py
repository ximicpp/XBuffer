"""Compare paired skew.cpp images prepared by review_stable.py."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median

from check_hot import replay_tails
from review_stable import MODES, PADS, TAGS, digest, pin, rows

METRICS = "p50 p95 p99 grow_p50 grow_p95 grow_p99".split()
CASES = ("even_cold", "skew_cold", "even_warm", "skew_warm")


def measure(build, batches):
    manifest = json.loads((build / "manifest.json").read_text())
    for turn in range(32):
        pad = PADS[(turn // 2 + 2 * (turn % 2)) % 4]
        for mode in (MODES if turn % 4 < 2 else MODES[::-1]):
            results = {}
            for tag in (TAGS if turn % 2 == 0 else TAGS[::-1]):
                exe = build / f"skew_{tag}_{mode}_{pad}.exe"
                assert digest(exe) == manifest["images"][exe.name][0]
                recorded = rows(exe, "skew", batches)
                assert len(recorded) == 4
                assert all(len(r) == 11 and r[0] == "time" and int(r[3]) == batches for r in recorded)
                results[tag] = recorded
            for x, y in zip(*(results[tag] for tag in TAGS), strict=True):
                assert x[:4] == y[:4] and x[7] == y[7] and int(x[7]) > 0
                assert x[1] in ("0", "1") and x[2] in ("0", "1")
                case = ("skew" if x[1] == "1" else "even") + ("_cold" if x[2] == "1" else "_warm")
                yield [turn, mode, pad, case, batches, int(x[7]),
                       *map(int, x[4:7] + x[8:] + y[4:7] + y[8:])]
        print("Tail round", turn + 1, flush=True)


def save(data, out, batches, tags=("g15", "g16")):
    with (out / "tail_long.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("round mode pad case n growth".split() +
                   [t + "_" + k for t in tags for k in METRICS])
        w.writerows(data)
    with (out / "tail_long_summary.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["mode", "case", "stat", *(t + "_ns" for t in tags),
                    "paired_pct", "wins", "pairs", "pad0", "pad1", "pad16", "pad32"])
        for mode in MODES:
            for case in CASES:
                sample = [r for r in data if r[1] == mode and r[3] == case]
                assert len(sample) == 32
                for k, key in enumerate(METRICS, 6):
                    changes = [100 * (r[k + len(METRICS)] / r[k] - 1) for r in sample]
                    by_pad = [median(c for c, r in zip(changes, sample, strict=True) if r[2] == p)
                              for p in PADS]
                    w.writerow([mode, case, key, median(r[k] for r in sample),
                                median(r[k + len(METRICS)] for r in sample), round(median(changes), 3),
                                sum(c < 0 for c in changes), len(changes), *(round(v, 3) for v in by_pad)])
    replay_tails(out, batches, tags)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--batches", type=int, default=1024, choices=(1024, 2048, 4096))
    parser.add_argument("--cpu", type=int, default=6)
    labels = parser.add_mutually_exclusive_group()
    labels.add_argument("--g17", dest="tags", action="store_const", const=("g16", "g17"),
                        help="Use G16 and G17 images in this order")
    labels.add_argument("--g18", dest="tags", action="store_const", const=("g17", "g18"),
                        help="Use G17 and G18 images in this order")
    labels.add_argument("--g19", dest="tags", action="store_const", const=("g18", "g19"),
                        help="Use G18 and G19 images in this order")
    labels.add_argument("--g20", dest="tags", action="store_const", const=("g19", "g20"),
                        help="Use G19 and G20 images in this order")
    labels.add_argument("--g21", dest="tags", action="store_const", const=("g20", "g21"),
                        help="Use G20 and G21 images in this order")
    parser.set_defaults(tags=("g15", "g16"))
    args = parser.parse_args()
    if not __debug__:
        parser.error("enable assertions")
    pin(args.cpu)
    args.out.mkdir()
    save(list(measure(args.build.resolve(), args.batches)), args.out, args.batches, args.tags)
