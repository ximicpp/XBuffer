"""Windows x64. Paired public owner arrays, including allocation and release."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess
from compare import pin
from review_stable import HERE, digest, MODES

TAGS = ["slot", "g15", "before", "after"]
N = 65536
LIMITS = [0, 256, 960]
RAW = ("turn position tag off count limit reserved observe wave bytes capacity moved "
       "create write destroy trim index_private private resident peak idle trimmed").split()
SUMMARY = ("limit reserved warm tag host_bytes capacity moved index_mib private_mib "
           "resident_mib peak_mib idle_mib trimmed_mib create_ns destroy_ns pair_ns write_ns "
           "full_ns pair_vs_before full_vs_before pair_vs_slot full_vs_slot pair_vs_g15 full_vs_g15 "
           "pair_wins_before full_wins_before pairs").split()


def prepare(out, roots, *, tags=TAGS, source="host_storage.cpp"):
    out.mkdir()
    hashes = {}
    for tag, root in zip(tags, roots, strict=True):
        for mode in MODES:
            name = tag + "_" + mode
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            if tag == "slot":
                flags.append("/DDENSITY_SLOT")
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + str(root.resolve()),
                            "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", HERE / source],
                           cwd=out, check=True)
            hashes[name] = digest(out / (name + ".exe"))
    (out / "manifest.json").write_text(json.dumps(hashes))


def plan():
    for turn in range(9):
        for limit in LIMITS if turn % 2 else LIMITS[::-1]:
            for reserved in (1, 0) if turn % 2 else (0, 1):
                for mode in MODES if (turn + reserved) % 2 else MODES[::-1]:
                    order = TAGS if turn < 4 else TAGS[::-1]
                    off = int(mode == "off")
                    k = (turn + off * 2 + reserved) % len(order)
                    for pos, tag in enumerate(order[k:] + order[:k]):
                        yield (turn, pos, tag, off, N, limit, reserved, int(turn == 8))


def measure(build, out, cpu):
    pin(cpu)
    out.mkdir()
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert sha == digest(build / (name + ".exe"))
    with (out / "owners.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(RAW)
        for key in plan():
            turn, pos, tag, off, *args = key
            exe = build / (tag + ("_off.exe" if off else "_on.exe"))
            rows = subprocess.check_output([exe, *map(str, args)], text=True, timeout=60)
            for wave, r in zip(range(3), csv.reader(rows.splitlines()), strict=True):
                assert list(map(int, r[:6])) == [off, *args, wave]
                w.writerow([turn, pos, tag, *r])
            if key[1] == 3 and key[3] == key[6] == 0:
                f.flush()
                print("turn", turn, "limit", key[5], flush=True)


def check(out, save=False):
    values = {}
    sizes = {}
    with (out / "owners.csv").open(newline="") as f:
        it = csv.reader(f)
        assert next(it) == RAW
        for key in plan():
            for wave in range(3):
                fields = next(it)
                assert fields[:9] == list(map(str, [*key, wave]))
                r = {k: int(v) for k, v in zip(RAW, fields, strict=True) if k != "tag"}
                turn, _, tag, off, n, limit, reserved, observe = key
                assert sizes.setdefault(tag, r["bytes"]) == r["bytes"]
                if reserved:
                    assert r["capacity"] == n and not r["moved"]
                else:
                    assert r["capacity"] >= n and r["moved"] >= n
                assert min(r[k] for k in ("create", "write", "destroy")) > 0
                assert (r["peak"] >= r["private"] > 0 and r["resident"] > 0) if observe else r["peak"] == 0
                r["pair"] = r["create"] + r["destroy"]
                r["full"] = r["pair"] + r["write"]
                values[limit, reserved, tag, turn, off, wave] = r
        assert next(it, None) is None
    assert sizes["after"] == 256 and sizes["before"] in (256, 320)
    summaries = []
    for limit in LIMITS:
        for reserved in (0, 1):
            for warm in (0, 1):
                waves = (1, 2) if warm else (0,)

                def metric(tag, field, turn, off):
                    return median(values[limit, reserved, tag, turn, off, wave][field] for wave in waves)

                def timing(tag, field):
                    return [metric(tag, field, t, off) for t in range(8) for off in (0, 1)]

                for tag in TAGS:
                    m = values[limit, reserved, tag, 8, 0, waves[0]]
                    row = [limit, reserved, warm, tag, m["bytes"], m["capacity"], m["moved"]]
                    for field in ("index_private", "private", "resident", "peak", "idle", "trimmed"):
                        row.append(round(median(metric(tag, field, 8, off) for off in (0, 1)) / (1 << 20), 3))
                    for field in ("create", "destroy", "pair", "write", "full"):
                        row.append(round(median(timing(tag, field)) / N, 3))
                    wins = []
                    for ref in ("before", "slot", "g15"):
                        for field in ("pair", "full"):
                            diff = [100 * (a / b - 1) for a, b in zip(timing(tag, field), timing(ref, field), strict=True)]
                            row.append(round(median(diff), 3))
                            if ref == "before":
                                wins.append(sum(v < 0 for v in diff))
                    summaries.append([*row, *wins, len(diff)])
    path = out / "owner_summary.csv"
    if save:
        with path.open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow(SUMMARY)
            w.writerows(summaries)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [SUMMARY, *[list(map(str, r)) for r in summaries]]
    print(len(values) // 3, "owner processes,", len(values), "waves and", len(summaries), "paired summaries checked")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=4, type=Path, metavar=("G14", "G15", "BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    parser.add_argument("--cpu", type=int, default=6)
    a = parser.parse_args()
    if not __debug__:
        parser.error("enable assertions")
    if a.prepare:
        prepare(a.directory, a.prepare)
    elif a.measure:
        measure(a.directory, a.measure, a.cpu)
        check(a.measure, save=True)
    else:
        check(a.directory)
