"""Windows x64 MSVC. Four exact-limit mixes, timed separately from VM queries."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from mass import COLUMNS, HERE, MODES, digest, pin

TAGS = ("slot", "stable", "before", "after")
PATTERNS = ("default_960", "960_961", "four", "blocked")
N = 32768
CYCLES = 3


def prepare(out, roots):
    out.mkdir()
    images = {}
    for mode in MODES:
        for tag, root in zip(TAGS, roots, strict=True):
            name = f"{tag}_{mode}"
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            policy = "/DDENSITY_SLOT" if tag == "slot" else "/DDENSITY_STABLE"
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", "/DMIXED_LIMITS", policy, *flags,
                            "/I" + str(root.resolve()), "/Fo:" + name + ".obj", "/Fe:" + name + ".exe",
                            HERE / "mass.cpp"], cwd=out, check=True)
            exe = out / (name + ".exe")
            for i in range(1, 5):
                trial(exe, i, mode, tag, True, 512)
            images[name] = digest(exe)
    (out / "manifest.json").write_text(json.dumps(images, indent=2))


def trial(exe, pattern, mode, tag, observe, n=N):
    text = subprocess.check_output([exe, str(n), str(pattern), str(CYCLES), str(int(observe))], text=True)
    rows = list(csv.reader(text.splitlines()))
    assert rows[0][0] == "start" and int(rows[0][-1]) == (mode == "off")
    work = {int(r[1]): r[3] for r in rows if r[0] == "work"}
    times, memory = [], []
    for kind, *r in rows:
        if kind == "time":
            cycle, a, b, c, d, used = r
            assert int(used) == 72 * n
            times.append([cycle, a, b, round(float(a) + float(b), 4), work[int(cycle)], c, d])
        if kind == "mem":
            sample = dict(zip(COLUMNS["mem"].split(), r, strict=True))
            phase, cycle = sample["phase"], int(sample["cycle"])
            if phase == "live":
                assert int(sample["used"]) == 72 * n
            if tag == "after":
                assert int(sample["misses"]) == n
                assert int(sample["hits"]) == min(cycle, CYCLES - 1) * n
                assert int(sample["idle"]) == (n if phase == "idle" else 0)
                if phase == "trim":
                    assert all(int(sample[k]) == 0 for k in ("mapped", "committed", "resident"))
            memory.append([*r, int(sample["private_delta"]) + int(rows[0][2])])
    assert len(times) == len(work) == CYCLES and len(memory) == (2 * CYCLES + 1) * observe
    assert rows[-1 if not observe else -2][0] == "trim"
    return times, memory, rows[-1 if not observe else -2][1]


def measure(build, out):
    out.mkdir()
    pin(6)
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert digest(build / (name + ".exe")) == sha
    prefix = "pattern mode turn position tag "
    # Each revision appears in each ordinal position twice, alternating direction.
    with (out / "mixed_time.csv").open("w", newline="") as tf, (out / "mixed_mem.csv").open("w", newline="") as mf:
        tw, mw = (csv.writer(f, lineterminator="\n") for f in (tf, mf))
        tw.writerow((prefix + "cycle create destroy pair full create_batch99 destroy_batch99 trim_ns").split())
        mw.writerow((prefix + COLUMNS["mem"] + " private_with_lookup").split())
        for i, pattern in enumerate(PATTERNS, 1):
            for turn in range(9):
                rotate = turn // 2 % len(TAGS)
                order = TAGS[rotate:] + TAGS[:rotate]
                for mode in (MODES if turn % 2 else MODES[::-1]):
                    for pos, tag in enumerate(order if turn % 2 else order[::-1]):
                        exe = build / f"{tag}_{mode}.exe"
                        times, memory, trim = trial(exe, i, mode, tag, turn == 8)
                        key = [pattern, mode, turn, pos, tag]
                        if memory:
                            mw.writerows([*key, *r] for r in memory)
                        else:
                            tw.writerows([*key, *r, trim] for r in times)
            tf.flush()
            mf.flush()
            print(pattern, flush=True)
    with (out / "mixed_time.csv").open() as f:
        rows = list(csv.DictReader(f))
    with (out / "mixed_summary.csv").open("w", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        fields = "create destroy pair full create_batch99 destroy_batch99 trim_ns".split()
        writer.writerow(["pattern", "tag", "cycle", *fields])
        for pattern in PATTERNS:
            for tag in TAGS:
                for cycle in ("0", "2"):
                    data = [r for r in rows if (r["pattern"], r["tag"], r["cycle"]) == (pattern, tag, cycle)]
                    assert len(data) == 16
                    writer.writerow([pattern, tag, cycle, *[round(median(float(r[k]) for r in data), 2) for k in fields]])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=4, type=Path, metavar=("G14", "G15", "BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    else:
        measure(args.build.resolve(), args.measure)
