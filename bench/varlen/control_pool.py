"""Windows x64. Compare control acquisition and retirement with matched owner work."""
import argparse
import csv
import json
from pathlib import Path
import random
from statistics import median
import subprocess

from owner_workers import FIELDS
from review_stable import HERE, MODES, digest


TAGS = ("before", "after")
PATHS = ("plain", "acquire", "proxy", "regular")
# Worker count, handoff, explicit payload maximum. All runs check 72 bytes per owner.
CASES = ((1, 0, 0), (2, 0, 0), (4, 0, 0), (2, 1, 0), (1, 0, 960), (4, 0, 960))
N, CYCLES = 32768, 5
KEY = "turn mode path limit tag"
METRICS = "create write verify destroy pair full live_mib idle_mib"


def trial(root, tag, mode, path, case, n=N):
    probe = path != "regular"
    exe = root / f"{tag}_{mode}_{int(probe)}.exe"
    workers, handoff, limit = case
    args = [n, workers, handoff, CYCLES, limit]
    if probe:
        args.append(PATHS.index(path))
    output = subprocess.check_output([exe, *map(str, args)], text=True)
    rows = list(csv.reader(output.splitlines()))
    assert len(rows) == CYCLES + 1 and rows[-1][0] == "trim"
    return rows[:-1]


def prepare(root, sources):
    root.mkdir()
    images = {}
    for tag, headers in zip(TAGS, sources, strict=True):
        for mode in MODES:
            for probe in (0, 1):
                name = f"{tag}_{mode}_{probe}"
                flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
                if probe:
                    flags.append("/DCONTROL_PROBE")
                subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                                "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + str(headers.resolve()),
                                "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", HERE / "owner_workers.cpp"],
                               cwd=root, check=True)
                images[name] = digest(root / (name + ".exe"))
                for path in PATHS[:-1] if probe else PATHS[-1:]:
                    trial(root, tag, mode, path, CASES[3], 512)
    (root / "manifest.json").write_text(json.dumps(images, indent=2))


def schedule():
    for turn in range(4):
        jobs = [(mode, case) for mode in MODES for case in CASES]
        random.Random(3611 + turn).shuffle(jobs)
        for mode, case in jobs:
            for path in PATHS[turn:] + PATHS[:turn]:
                tags = TAGS if (turn + PATHS.index(path) + MODES.index(mode)) % 2 else TAGS[::-1]
                for tag in tags:
                    yield (turn, mode, path, case[-1], tag), case


def measure(root, out):
    manifest = json.loads((root / "manifest.json").read_text())
    assert len(manifest) == 8
    for name, sha in manifest.items():
        assert digest(root / (name + ".exe")) == sha
    out.mkdir()
    with (out / "controls.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow((KEY + " " + FIELDS).split())
        for i, (key, case) in enumerate(schedule()):
            if i % 48 == 0:
                f.flush()
                print(i, "processes done", flush=True)
            for row in trial(root, key[-1], key[1], key[2], case):
                w.writerow([*key, *row])
    check(out, True)


def metrics(rows):
    def ns(field):
        return sum(r[field] for r in rows) / (N * len(rows))
    make, write, verify, drop = map(ns, ("create", "write", "verify", "destroy"))
    return (make, write, verify, drop, make + drop, make + write + verify + drop,
            max(r["live_private"] for r in rows) / 2**20, max(r["idle_private"] for r in rows) / 2**20)


def check(root, save=False):
    samples = {}
    with (root / "controls.csv").open(newline="") as f:
        reader = csv.DictReader(f)
        assert reader.fieldnames == (KEY + " " + FIELDS).split()
        for key, case in schedule():
            turn, mode, path, limit, tag = key
            workers, handoff, _ = case
            rows = []
            for cycle in range(CYCLES):
                row = next(reader)
                assert [row[k] for k in KEY.split()] == list(map(str, key))
                r = {k: int(row[k]) for k in FIELDS.split()}
                assert [r[k] for k in FIELDS.split()[:5]] == [N, workers, handoff, cycle, int(mode == "off")]
                assert min(r["create"], r["write"], r["verify"], r["destroy"]) > 0
                assert r["hits"] + r["misses"] == N and N <= r["idle"] <= N + 128 * handoff
                assert (N - 128 * handoff <= r["hits"] <= N) if cycle else r["hits"] == 0
                rows.append(r)
            for phase, group in (("cold", rows[:1]), ("warm", rows[1:])):
                samples[case, mode, path, phase, turn, tag] = metrics(group)
        assert next(reader, None) is None
    table = ["workers handoff limit mode path phase metric before after paired_pct wins pairs".split()]
    for case in CASES:
        for mode in MODES:
            for path in PATHS:
                for phase in ("cold", "warm"):
                    for i, name in enumerate(METRICS.split()):
                        a, b = [[samples[case, mode, path, phase, t, tag][i] for t in range(4)] for tag in TAGS]
                        ratios = [100 * (y / x - 1) for x, y in zip(a, b, strict=True)]
                        table.append([*case, mode, path, phase, name, round(median(a), 3), round(median(b), 3),
                                      round(median(ratios), 3), sum(v < 0 for v in ratios), len(ratios)])
    summary = root / "controls_summary.csv"
    if save:
        with summary.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with summary.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]
    print("Verified", len(samples) // 2, "processes and", len(table) - 1, "summaries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=2, type=Path, metavar=("BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.prepare:
        prepare(args.path.resolve(), args.prepare)
    elif args.measure:
        measure(args.path.resolve(), args.measure)
    else:
        check(args.path.resolve())
