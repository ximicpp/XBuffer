"""MSVC x64. Check sparse directory growth after repeated releases."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from mass import HERE, MODES, digest, pin

TAGS = ("before", "after")
# Simultaneously live owners, rounds, trim on each round, explicit maximum (0 for default).
CASES = ((8192, 40, 1, 0), (69632, 48, 0, 0), (128, 256, 1, 1 << 26))
KEY = "owners rounds trim limit mode turn position tag"
FIELDS = "cycle leaves live_private idle_private idle hits misses create_ns destroy_ns trim_ns no_exceptions"
SUMMARY = "first_leaves last_leaves live_kib trimmed_kib hits misses create_ns destroy_ns trim_ns all_ns"


def trial(exe, case):
    text = subprocess.check_output([exe, *map(str, case)], text=True)
    return [dict(zip(FIELDS.split(), row, strict=True)) for row in csv.reader(text.splitlines())]


def prepare(build, roots):
    build.mkdir()
    images = {}
    for mode in MODES:
        for tag, root in zip(TAGS, roots, strict=True):
            name = f"{tag}_{mode}"
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + str(root.resolve()),
                            "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", HERE / "region_reuse.cpp"],
                           cwd=build, check=True)
            exe = build / (name + ".exe")
            case = (128, 3, 1, 0)
            metrics(trial(exe, case), case, mode)
            images[name] = digest(exe)
    (build / "manifest.json").write_text(json.dumps(images, indent=2))


def measure(build, out):
    out.mkdir()
    pin(6)
    images = json.loads((build / "manifest.json").read_text())
    with (out / "region_reuse.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow((KEY + " " + FIELDS).split())
        for case in CASES:
            for turn in range(4):
                for mode in (MODES if turn % 2 else MODES[::-1]):
                    order = TAGS if (turn % 2) == (mode == "off") else TAGS[::-1]
                    for pos, tag in enumerate(order):
                        name = f"{tag}_{mode}"
                        exe = build / (name + ".exe")
                        assert images[name] == digest(exe)
                        data = trial(exe, case)
                        metrics(data, case, mode)
                        for row in data:
                            w.writerow([*case, mode, turn, pos, tag, *row.values()])
            f.flush()
            print(case, flush=True)
    check(out, write=True)


def metrics(data, case, mode):
    n, rounds, trim, _ = case
    assert len(data) == rounds
    rows = [{k: int(r[k]) for k in FIELDS.split()} for r in data]
    prev = hits = 0
    for i, r in enumerate(rows):
        assert r["cycle"] == i and r["no_exceptions"] == (mode == "off")
        assert r["leaves"] > 0 and r["leaves"] >= prev
        prev = r["leaves"]
        assert r["hits"] == hits and hits + r["misses"] == n * (i + 1)
        if trim or i == rounds - 1:
            assert r["idle"] == 0
        else:
            allowed = {min(n, 65537)}
            if i and not case[3]:
                # Includes the fixed-budget historical images and fallback
                # when the second budget is unavailable.
                allowed.add(min(n, 131073))
            assert r["idle"] in allowed
        hits += r["idle"]
    last = rows[-1]
    times = [sum(r[k] for r in rows) / (rounds * n) for k in ("create_ns", "destroy_ns", "trim_ns")]
    return (rows[0]["leaves"], last["leaves"], last["live_private"] / 1024,
            last["idle_private"] / 1024, last["hits"], last["misses"], *times, sum(times))


def check(out, write=False):
    with (out / "region_reuse.csv").open(newline="") as f:
        rows = list(csv.DictReader(f))
    assert len(rows) == sum(r for _, r, _, _ in CASES) * 8 * len(TAGS)
    table = [[*KEY.split()[:4], "tag", *SUMMARY.split()]]
    for case in CASES:
        data = [r for r in rows if tuple(int(r[k]) for k in KEY.split()[:4]) == case]
        for tag in TAGS:
            samples = []
            for mode in MODES:
                pairs = [r for r in data if (r["tag"], r["mode"]) == (tag, mode)]
                for turn in range(4):
                    run = [r for r in pairs if int(r["turn"]) == turn]
                    order = TAGS if (turn % 2) == (mode == "off") else TAGS[::-1]
                    assert all(int(r["position"]) == order.index(tag) for r in run)
                    samples.append(metrics(run, case, mode))
            table.append([*case, tag, *[round(median(v), 3) for v in zip(*samples, strict=True)]])
    path = out / "region_reuse_summary.csv"
    if write:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]
    print(f"Verified {len(rows)} cycles and {len(table)-1} summaries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=2, type=Path, metavar=("BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    elif args.measure:
        measure(args.build.resolve(), args.measure)
    else:
        check(args.build.resolve())
