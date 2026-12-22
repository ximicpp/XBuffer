"""Windows x64. Compare matched serial and split VM activation in fresh processes."""
import argparse
import csv
from pathlib import Path
from statistics import median
import subprocess

CASES = [(1, 0)] + [(g, m) for g in (16, 128, 1024) for m in (0, 1, 2)]
HEAD = "turn position n stride group parallel reserve activate cycles verify retire private resident faults".split()
OUT = "stride group parallel activation_ns change_pct wins pairs cycles verify_ns retire_ns private_mib ws_mib faults".split()
N = 32768


def schedule():
    for turn in range(len(CASES)):
        order = CASES[turn:] + CASES[:turn]
        for stride in (4096, 4194304) if turn % 2 else (4194304, 4096):
            for position, (group, mode) in enumerate(order if stride == 4194304 else order[::-1]):
                yield turn, position, N, stride, group, mode


def measure(exe, out):
    out.mkdir()
    with (out / "activation.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(HEAD)
        for key in schedule():
            txt = subprocess.check_output([exe, *map(str, key[2:])], text=True, timeout=60)
            w.writerow([*key[:2], *map(int, txt.strip().split(","))])
            if key[1] + 1 == len(CASES):
                f.flush()
                print("turn", key[0], "stride", key[3], flush=True)


def check(out, save):
    values = {}
    with (out / "activation.csv").open(newline="") as f:
        records = csv.reader(f)
        assert next(records) == HEAD
        for key, record in zip(schedule(), records, strict=True):
            r = tuple(map(int, record))
            assert r[:6] == key and len(r) == len(HEAD)
            assert min(r[6:]) > 0
            turn, _, _, stride, group, mode = key
            values[stride, group, mode, turn] = dict(zip(HEAD, r, strict=True))

    result = []
    for stride in (4096, 4194304):
        for group, mode in CASES:
            sample = [values[stride, group, mode, i] for i in range(len(CASES))]
            change = [100 * (v["activate"] / values[stride, 1, 0, v["turn"]]["activate"] - 1)
                      for v in sample]

            def metric(name, divisor=N):
                return round(median(r[name] / divisor for r in sample), 3)

            result.append([stride, group, mode, metric("activate"), round(median(change), 3),
                           sum(v < 0 for v in change), len(sample), metric("cycles"),
                           metric("verify"), metric("retire"), metric("private", 1 << 20),
                           metric("resident", 1 << 20), metric("faults", 1)])
    path = out / "activation_summary.csv"
    if save:
        with path.open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow(OUT)
            w.writerows(result)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [OUT, *[list(map(str, r)) for r in result]]
    print("200 VM activation processes and 20 paired summaries checked")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--measure", type=Path, metavar="EXE")
    args = parser.parse_args()
    if not __debug__:
        parser.error("enable assertions")
    if args.measure:
        measure(args.measure.resolve(), args.out)
    check(args.out, bool(args.measure))
