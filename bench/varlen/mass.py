"""Run on an idle Windows x64 host. Separate timing from inspecting memory."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess
from compare import pin
from review_stable import HERE, digest, MODES

FLAGS = dict(main="BASE_MAIN", slot="BASE_SLOT", fixed="SAME_LIMIT", g15="CANDIDATE", old="OLD_STABLE")
CASES = [(64, 0), (2048, 0), (16384, 0), (2048, 256), (2048, 4096)]
COLUMNS = {
    "mem": "cycle phase used logical mapped committed resident private_delta ws_delta idle idle_map idle_commit hits misses slab_map",
    "time": "cycle create_ns destroy_ns create_batch99_ns destroy_batch99_ns used",
    "trim": "trim_ns",
    "start": "owner_bytes lookup_bytes base_ws no_exceptions",
}


def prepare(out, roots):
    out.mkdir()
    meta = {}
    for mode in MODES:
        for tag, flag in FLAGS.items():
            root = roots[0 if tag == "main" else 2 if tag == "g15" else 1]
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            name = tag + "_" + mode
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/D" + flag, "/I" + str(root.resolve()),
                            "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", HERE / "mass.cpp"], cwd=out, check=True)
            meta[name] = digest(out / (name + ".exe"))
    (out / "manifest.json").write_text(json.dumps(meta))


def measure(build, out, cpu):
    out.mkdir()
    pin(cpu)
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert sha == digest(build / (name + ".exe"))
    tables = {k: [] for k in COLUMNS}
    prefix = "mode tag count initial observe round".split()
    work = {}
    for n, size in CASES + [(65536, 0)]:
        # The 64 MiB G14 reference runs separately as a memory control.
        # Four balanced cyclic orders and a separate run with OS queries.
        for turn in range(5):
            observe = int(turn == 4)
            for mode in (MODES if turn % 2 else MODES[::-1]):
                tags = list(FLAGS)[:4]
                tags = tags[turn:] + tags[:turn]
                if observe and n in (2048, 16384) and size == 0:
                    tags.append("old")
                for tag in tags:
                    exe = build / (tag + "_" + mode + ".exe")
                    cycles = 3
                    text = subprocess.check_output([exe, str(n), str(size), str(cycles), str(observe)], text=True)
                    rows = list(csv.reader(text.splitlines()))
                    assert [r[0] for r in rows].count("time") == cycles
                    assert rows[0][0] == "start" and int(rows[0][-1]) == (mode == "off")
                    for kind, *r in rows:
                        assert len(r) == len(COLUMNS[kind].split())
                        if kind == "time":
                            assert work.setdefault(n, r[-1]) == r[-1]
                        if kind == "mem" and tag == "g15":
                            if r[1] == "live":
                                assert int(r[4]) == n * 4194304
                                assert int(r[5]) == n * (8192 if size == 4096 else 4096)
                            if r[1] == "trim":
                                assert int(r[4]) == int(r[9]) == 0
                        tables[kind].append([mode, tag, n, size, observe, turn, *r])
            print(n, size, turn, flush=True)
        for kind, rows in tables.items():
            with (out / (kind + ".csv")).open("w", newline="") as f:
                writer = csv.writer(f, lineterminator="\n")
                writer.writerow(prefix + COLUMNS[kind].split())
                writer.writerows(rows)
    summary(out)


def summary(out):
    groups = {}
    for row in csv.DictReader((out / "time.csv").open()):
        if int(row["observe"]):
            continue
        key = tuple(row[k] for k in "count initial mode tag cycle".split())
        a, b, c, d = [float(row[k]) for k in COLUMNS["time"].split()[1:5]]
        groups.setdefault(key, []).append([a, b, a + b, c, d, 1000 / (a + b)])
    with (out / "summary.csv").open("w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(("count initial mode tag cycle create_ns destroy_ns sum_ns "
                    "create_batch99_ns destroy_batch99_ns million_per_s").split())
        for key, group in groups.items():
            assert len(group) == 4
            w.writerow([*key, *(round(median(col), 4) for col in zip(*group))])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--prepare", type=Path, nargs=3, metavar=("MAIN", "G14", "G15"))
    parser.add_argument("--measure", type=Path)
    parser.add_argument("--cpu", type=int, default=6)
    args = parser.parse_args()
    if not __debug__ or bool(args.prepare) == bool(args.measure):
        parser.error("choose --prepare or --measure and keep assertions enabled")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    else:
        measure(args.build.resolve(), args.measure, args.cpu)
