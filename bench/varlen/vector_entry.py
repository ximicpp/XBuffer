"""Does moving a factory result explain the vector cost? Windows x64."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from host_storage import MODES, N, digest, pin, prepare

TAGS = ("slot", "g15", "g16")
CASES = [(0, 0), (1, 0), (1, 1), (0, 1)]
HEAD = "turn position tag off n limit direct keep wave bytes reserve create work destroy release".split()
SUMMARY = ("tag limit direct keep cold_pair warm_create warm_destroy warm_pair warm_full four_wave_avg "
           "paired_cold paired_warm paired_full paired_four_wave wins_cold wins_warm wins_full wins_four_wave pairs").split()


def plan():
    for turn in range(4):
        for limit in (0, 960) if turn % 2 else (960, 0):
            for mode in MODES if turn % 2 else MODES[::-1]:
                off = int(mode == "off")
                start = (turn + off) % len(TAGS)
                for tag in TAGS[start:] + TAGS[:start]:
                    i = (turn + off * 2) % len(CASES)
                    order = CASES[i:] + CASES[:i]
                    for pos, (direct, keep) in enumerate(order if not off else order[::-1]):
                        yield turn, pos, tag, off, N, limit, direct, keep


def run(build, out):
    pin(6)
    out.mkdir()
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert sha == digest(build / (name + ".exe"))
    with (out / "entries.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(HEAD)
        for turn, pos, tag, off, n, limit, direct, keep in plan():
            exe = build / (tag + ("_off.exe" if off else "_on.exe"))
            lines = subprocess.check_output([exe, *map(str, (limit, direct, keep))], text=True, timeout=60)
            for wave, r in zip(range(4), csv.reader(lines.splitlines()), strict=True):
                assert list(map(int, r[:6])) == [off, n, limit, direct, keep, wave]
                w.writerow([turn, pos, tag, *r])
            if pos == 3 and off:
                f.flush()
                print(turn, tag, limit, flush=True)


def check(out, save=False):
    groups = {}
    with (out / "entries.csv").open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == HEAD
        for key in plan():
            turn, pos, tag, off, n, limit, direct, keep = key
            waves = []
            for wave in range(4):
                fields = next(rows)
                assert fields[:9] == list(map(str, [*key, wave]))
                size, reserve, create, work, destroy, release = map(int, fields[9:])
                assert size == (256 if tag == "g16" else 320)
                assert min(create, destroy, work) > 0 and min(reserve, release) >= 0
                pair = reserve + create + destroy + release
                waves.append([create, destroy, pair, pair + work])
            groups[tag, limit, direct, keep, turn, off] = [
                waves[0][2], *map(median, zip(*waves[1:])), sum(w[3] for w in waves) / 4]
        assert next(rows, None) is None

    data = []
    for tag in TAGS:
        for limit in (0, 960):
            def samples(direct, keep):
                return [groups[tag, limit, direct, keep, t, off] for t in range(4) for off in (0, 1)]
            for direct, keep in CASES:
                curr = samples(direct, keep)
                ref = samples(0, 0)
                stats = [round(median(col) / N, 3) for col in zip(*curr)]
                changes = [[100 * (a[i] / b[i] - 1) for a, b in zip(curr, ref, strict=True)] for i in (0, 3, 4, 5)]
                data.append([tag, limit, direct, keep, *stats, *[round(median(c), 3) for c in changes],
                             *[sum(x < 0 for x in c) for c in changes], len(curr)])
    result = out / "entry_summary.csv"
    if save:
        with result.open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow(SUMMARY)
            w.writerows(data)
    with result.open(newline="") as f:
        assert list(csv.reader(f)) == [SUMMARY, *[list(map(str, row)) for row in data]]
    print("192 vector entry processes, 768 waves and 24 summaries checked")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--prepare", nargs=3, type=Path, metavar=("G14", "G15", "G16"))
    group.add_argument("--measure", type=Path)
    group.add_argument("--check", action="store_true")
    a = parser.parse_args()
    if not __debug__:
        parser.error("enable assertions")
    if a.prepare:
        prepare(a.directory, a.prepare, tags=TAGS, source="vector_entry.cpp")
    elif a.measure:
        run(a.directory, a.measure)
        check(a.measure, save=True)
    else:
        check(a.directory)
