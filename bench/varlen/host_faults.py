"""Paired Win64 host page activation. Check every cold and repeat wave."""
import argparse
import csv
from itertools import product
import json
from pathlib import Path
from statistics import median
import subprocess

from host_storage import MODES, N, TAGS, digest, pin, prepare

PHASES = "reserve touch create work destroy release".split()
FAULTS = "alloc_faults touch_faults create_faults work_faults".split()
HEAD = "turn position tag off count direct mode wave bytes".split() + PHASES + FAULTS
METRICS = PHASES + FAULTS + ["pair", "full"]
SUMMARY = ("tag direct mode cold".split() + METRICS +
           "pair_vs_lazy pair_vs_before pair_vs_slot full_vs_before wins_before pairs".split())


def plan():
    for turn in range(4):
        for direct in (0, 1):
            for mode in (range(4) if turn % 2 else reversed(range(4))):
                for setting in (MODES if (direct + turn + mode) % 2 else MODES[::-1]):
                    off = int(setting == "off")
                    order = TAGS if direct == off else TAGS[::-1]
                    i = (turn + mode) % len(order)
                    for pos, tag in enumerate(order[i:] + order[:i]):
                        yield turn, pos, tag, off, N, direct, mode


def run(build, out):
    pin(6)
    out.mkdir()
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert sha == digest(build / (name + ".exe"))
    with (out / "host_faults.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(HEAD)
        for turn, pos, tag, off, n, direct, mode in plan():
            exe = build / (tag + ("_off.exe" if off else "_on.exe"))
            text = subprocess.check_output([exe, str(direct), str(mode)], text=True, timeout=60)
            for row in csv.reader(text.splitlines()):
                w.writerow([turn, pos, tag, *row])
            if not pos:
                f.flush()
                print(turn, off, direct, mode, flush=True)


def check(out, save=False):
    data = {}
    with (out / "host_faults.csv").open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == HEAD
        for key in plan():
            turn, pos, tag, off, n, direct, mode = key
            for wave in range(4):
                fields = next(rows)
                size = 320 if tag in ("slot", "g15") else 256
                assert fields[:9] == list(map(str, [*key, wave, size]))
                obs = dict(zip(HEAD[9:], map(int, fields[9:]), strict=True))
                assert min(obs.values()) >= 0 and min(obs[k] for k in ("create", "work", "destroy")) > 0
                obs["pair"] = sum(obs[k] for k in PHASES if k != "work")
                obs["full"] = obs["pair"] + obs["work"]
                data[tag, direct, mode, turn, off, wave] = obs
        assert next(rows, None) is None

    output = [SUMMARY]
    for tag, direct, mode, cold in product(TAGS, range(2), range(4), (1, 0)):
        waves = (0,) if cold else (1, 2, 3)

        def series(metric, label=tag, policy=mode):
            return [median(data[label, direct, policy, t, o, i][metric] for i in waves)
                    for t, o in product(range(4), range(2))]

        def delta(metric, label, policy=mode):
            return [100 * (x/y - 1) for x, y in zip(series(metric), series(metric, label, policy), strict=True)]

        stats = [median(series(k)) / (1 if k in FAULTS else N) for k in METRICS]
        vs = delta("pair", "before")
        stats.extend(map(median, [delta("pair", tag, 0), vs, delta("pair", "slot"), delta("full", "before")]))
        output.append([tag, direct, mode, cold, *[round(x, 3) for x in stats], sum(p < 0 for p in vs), len(vs)])
    result = out / "host_faults_summary.csv"
    if save:
        with result.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(output)
    with result.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in output]
    print(len(data), "waves and", len(output) - 1, "paired summaries checked")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", type=Path)
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=4, type=Path, metavar=("G14", "G15", "BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    a = p.parse_args()
    if not __debug__:
        p.error("enable assertions")
    if a.prepare:
        prepare(a.directory, a.prepare, source="host_faults.cpp")
    elif a.measure:
        run(a.directory, a.measure)
        check(a.measure, True)
    else:
        check(a.directory)
