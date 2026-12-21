"""Windows x64. Run build and measurement separately, with Python 3.10+."""
import argparse
import csv
from itertools import permutations
import json
from pathlib import Path
from statistics import median
import subprocess

from mass import COLUMNS, HERE, MODES, digest, pin

TAGS = ("g14", "g15", "g16")
CASES = [(n, 0) for n in (64, 2048, 16384, 65536, 131072)] + [
    (65536, limit) for limit in (256, 960, 1984, 4032, 4033)] + [(131072, 960), (16384, 65472)]
FIELDS = dict(COLUMNS, work="cycle write_check_ns total_ns")
ORDERS = list(permutations(TAGS))


def prepare(out, roots):
    out.mkdir()
    images = {}
    for mode in MODES:
        for tag, root in zip(TAGS, roots, strict=True):
            name = tag + "_" + mode
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            flag = "/DDENSITY_SLOT" if tag == "g14" else "/DDENSITY_STABLE"
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, flag, "/I" + str(root.resolve()),
                            "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", HERE / "mass.cpp"], cwd=out, check=True)
            images[name] = digest(out / (name + ".exe"))
    (out / "manifest.json").write_text(json.dumps(images))


def measure(build, out, cpu):
    out.mkdir()
    pin(cpu)
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert sha == digest(build / (name + ".exe"))
    tables = {k: [] for k in FIELDS}
    for n, limit in CASES:
        for turn, order in enumerate(ORDERS + [TAGS]):
            observe = int(turn == len(ORDERS))
            for mode in (MODES if turn % 2 else MODES[::-1]):
                for pos, tag in enumerate(order):
                    exe = build / (tag + "_" + mode + ".exe")
                    text = subprocess.check_output([exe, str(n), str(limit), "3", str(observe)], text=True)
                    rows = list(csv.reader(text.splitlines()))
                    assert rows[0][0] == "start" and int(rows[0][-1]) == (mode == "off")
                    assert [r[0] for r in rows].count("time") == 3
                    assert [r[0] for r in rows].count("mem") == 7 * observe
                    for kind, *r in rows:
                        assert len(r) == len(FIELDS[kind].split())
                        if kind == "time":
                            assert int(r[-1]) == 72 * n
                        if kind == "mem" and tag != "g14":
                            if r[1] == "live":
                                width = 4096
                                if tag == "g16" and 0 < limit <= 4032:
                                    width = 1 << (limit + 63).bit_length()
                                # A partially retained page after cache saturation
                                # can keep its region header and unissued tail.
                                if width < 4096 and n > 65536 and int(r[0]):
                                    assert n * width <= int(r[5]) <= int(r[4])
                                else:
                                    assert int(r[5]) == n * width, (tag, n, limit, r)
                                if tag == "g16" and not limit and n > 65536 and int(r[0]):
                                    # Saturation can strand partial groups across cycles.
                                    slack = int(r[4]) - (n << 22)
                                    assert not slack % (1 << 22) and 0 <= slack <= int(r[0]) * (16 << 22)
                                elif tag == "g16" and 0 < limit <= (2 << 20) - 64:
                                    # These sizes fill whole granules even for subpage ranges.
                                    assert int(r[4]) == n << (limit + 63).bit_length()
                                else:
                                    assert int(r[4]) == n << 22
                            if r[1] == "trim":
                                assert int(r[4]) == int(r[9]) == 0
                        tables[kind].append([mode, tag, n, limit, observe, turn, pos, *r])
            print(n, limit, turn, flush=True)
        for kind, rows in tables.items():
            with (out / (kind + ".csv")).open("w", newline="") as f:
                writer = csv.writer(f, lineterminator="\n")
                writer.writerow("mode tag count limit observe round pos".split() + FIELDS[kind].split())
                writer.writerows(rows)
    summary(out)


def summary(out):
    groups = {}
    times = csv.DictReader((out / "time.csv").open())
    work = csv.DictReader((out / "work.csv").open())
    for row, whole in zip(times, work, strict=True):
        assert all(whole[k] == row[k] for k in row.keys() & whole.keys())
        if int(row["observe"]):
            continue
        key = tuple(row[k] for k in "count limit mode tag cycle".split())
        a, b, c, d = [float(row[k]) for k in COLUMNS["time"].split()[1:5]]
        total = float(whole["total_ns"])
        groups.setdefault(key, []).append([a, b, a + b, c, d, float(whole["write_check_ns"]), total, 1000 / total])
    with (out / "summary.csv").open("w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(("count limit mode tag cycle create_ns destroy_ns sum_ns create_batch99_ns "
                    "destroy_batch99_ns write_check_ns total_ns million_per_s").split())
        for key, group in groups.items():
            assert len(group) == len(ORDERS)
            w.writerow([*key, *(round(median(col), 4) for col in zip(*group))])
    compare_phases(out)


def compare_phases(out):
    """Pool both modes. Keep warm cycle 2 distinct from the first reuse."""
    def rows(name):
        with (out / (name + ".csv")).open() as f:
            return list(csv.DictReader(f))

    times, work, starts, mem, trim = map(rows, ("time", "work", "start", "mem", "trim"))
    mib = 1 << 20
    with (out / "comparison.csv").open("w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(("owners limit revision cold_create cold_destroy cold_pair warm_create warm_destroy "
                    "warm_pair cold_total warm_total mapped_mib commit_mib resident_mib private_mib "
                    "incl_lookup_mib idle_mib trimmed_mib trimmed_private_with_index_mib trim_ms").split())
        for n, cap in CASES:
            for tag in TAGS:
                def same(r):
                    return r["tag"] == tag and int(r["count"]) == n and int(r["limit"]) == cap

                def ns(samples, fields, cycle):
                    return median(sum(float(r[k]) for k in fields.split()) for r in samples
                                  if same(r) and r["observe"] == "0" and int(r["cycle"]) == cycle)

                lookup = {r["mode"]: int(r["lookup_bytes"]) for r in starts if same(r) and r["observe"] == "1"}

                def memory(field, phase="live", index=False):
                    return median((int(r[field]) + (lookup[r["mode"]] if index else 0)) / mib for r in mem
                                  if same(r) and r["phase"] == phase and r["cycle"] == ("3" if phase == "trim" else "0"))

                fields = ["create_ns", "destroy_ns", "create_ns destroy_ns"]
                values = [ns(times, key, cycle) for cycle in (0, 2) for key in fields]
                values.extend(ns(work, "total_ns", cycle) for cycle in (0, 2))
                values.extend(memory(k) for k in ("mapped", "committed", "resident", "private_delta"))
                values.extend([memory("private_delta", index=True), memory("committed", "idle"),
                               memory("committed", "trim"), memory("private_delta", "trim", True)])
                values.append(median(int(r["trim_ns"]) for r in trim if same(r) and r["observe"] == "0") / 1e6)
                w.writerow([n, cap, tag, *(round(v, 3) for v in values)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", type=Path, nargs=3, metavar=("G14", "G15", "G16"))
    action.add_argument("--measure", type=Path)
    parser.add_argument("--cpu", type=int, default=6)
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    else:
        measure(args.build.resolve(), args.measure, args.cpu)
