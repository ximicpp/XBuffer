"""Check Windows owner handoff and parallel activation with persistent workers."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from review_stable import HERE, MODES, digest

TAGS = ("slot", "stable", "before", "after", "vm")
# Population, worker count, handoff, cycles, explicit payload maximum.
CASES = ((32768, 1, 0, 3, 0), (32768, 2, 0, 3, 0), (32768, 4, 0, 3, 0),
         (2048, 2, 1, 8, 0), (32768, 2, 1, 4, 0), (65536, 2, 1, 5, 0),
         (32768, 2, 1, 4, 960))
FIELDS = "n threads handoff cycle noexc create write verify destroy hits misses idle live_private idle_private"
KEY = "limit turn mode position tag"
METRICS = "create_ns destroy_ns pair_ns full_ns hits misses idle live_mib idle_mib trim_ms trimmed_mib all_ms"


def trial(exe, case, mode):
    n, workers, handoff, cycles, limit = case
    raw = subprocess.check_output([exe, *map(str, case)], text=True)
    rows = list(csv.reader(raw.splitlines()))
    assert len(rows) == cycles + 1 and rows[-1][0] == "trim"
    for i, row in enumerate(rows[:-1]):
        assert list(map(int, row[:5])) == [n, workers, handoff, i, int(mode == "off")]
    return [r + rows[-1][1:] for r in rows[:-1]]


def prepare(build, roots):
    build.mkdir()
    images = {}
    for tag, root in zip(TAGS, [*roots, roots[-1]], strict=True):
        for mode in MODES:
            name = f"{tag}_{mode}"
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            if tag == "vm":
                flags.append("/DVM_ONLY")
            if tag == "slot":
                flags.append("/DSLOT")
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + str(root.resolve()),
                            "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", HERE / "owner_workers.cpp"],
                           cwd=build, check=True)
            exe = build / (name + ".exe")
            trial(exe, (512, 2, int(tag != "vm"), 3, 0), mode)
            if tag != "vm":
                trial(exe, (512, 2, 1, 3, 960), mode)
            images[name] = digest(exe)
    (build / "manifest.json").write_text(json.dumps(images, indent=2))


def schedule(case):
    tags = TAGS[:-1] if case[2] else TAGS
    for turn in range(len(tags)):
        order = tags[turn:] + tags[:turn]
        for mode in (MODES if turn % 2 else MODES[::-1]):
            for position, tag in enumerate(order if mode == "off" else order[::-1]):
                yield turn, mode, position, tag


def measure(build, out):
    out.mkdir()
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert digest(build / (name + ".exe")) == sha
    with (out / "workers.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow((KEY + " " + FIELDS + " trim trimmed_private").split())
        for case in CASES:
            for turn, mode, position, tag in schedule(case):
                for row in trial(build / f"{tag}_{mode}.exe", case, mode):
                    w.writerow([case[-1], turn, mode, position, tag, *row])
            f.flush()
            print(case, flush=True)
    check(out, True)


def check(root, write=False):
    with (root / "workers.csv").open(newline="") as f:
        rows = list(csv.DictReader(f))
    table = [("n threads handoff limit cycle tag samples " + METRICS).split()]
    index = 0
    for case in CASES:
        n, workers, handoff, cycles, limit = case
        samples = {}
        for turn, mode, position, tag in schedule(case):
            block = rows[index:index + cycles]
            index += cycles
            assert len(block) == cycles and len({(r["trim"], r["trimmed_private"]) for r in block}) == 1
            total = int(block[0]["trim"])
            for i, row in enumerate(block):
                assert [row[k] for k in KEY.split()] == list(map(str, (limit, turn, mode, position, tag)))
                r = {k: int(row[k]) for k in (FIELDS + " trim trimmed_private").split()}
                assert tuple(r[k] for k in FIELDS.split()[:5]) == (n, workers, handoff, i, int(mode == "off"))
                assert min(r["create"], r["destroy"], r["write"], r["verify"]) > 0
                if tag in ("slot", "vm"):
                    assert r["hits"] == r["misses"] == r["idle"] == 0
                else:
                    assert r["hits"] + r["misses"] == n and (i or not r["hits"])
                    if not handoff:
                        assert r["idle"] == n and (not i or r["hits"] == n)
                    elif tag == "after":
                        assert not i or r["hits"] >= n - 128
                        assert n <= r["idle"] <= n + 128
                    else:
                        assert not r["hits"] and r["idle"] >= n
                pair = r["create"] + r["destroy"]
                full = pair + r["write"] + r["verify"]
                total += full
                if i in (0, cycles - 1):
                    samples.setdefault((i, tag), []).append([
                        r["create"] / n, r["destroy"] / n, pair / n, full / n,
                        r["hits"], r["misses"], r["idle"], r["live_private"] / 2**20,
                        r["idle_private"] / 2**20, r["trim"] / 1e6, r["trimmed_private"] / 2**20,
                        total / 1e6 if i else ""])
        for (i, tag), group in samples.items():
            assert len(group) == (8 if handoff else 10)
            columns = zip(*group, strict=True)
            values = ["" if column[0] == "" else round(median(column), 3) for column in columns]
            table.append([n, workers, handoff, limit, i, tag, len(group), *values])
    assert index == len(rows)
    path = root / "workers_summary.csv"
    if write:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]
    print(f"Verified {len(rows)} phases and {len(table) - 1} summaries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=4, type=Path, metavar=("G14", "G15", "BEFORE", "AFTER"))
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
