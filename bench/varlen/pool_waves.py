"""Replay public Stable owners with an exact-capacity pool and the default cache."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from compare import pin
from host_storage import TAGS, prepare
from review_stable import MODES, digest

RAW = ("turn position tag off count keys observed wave setup create write destroy p99x64 "
       "hits misses cached mapped accessible metadata live ws idle trim cleared dropped").split()
FIELDS = ("count keys tag warm pairs setup_ns create_ns destroy_ns pair_ns full_ns p99_ns "
          "trim_ns total_ns metadata_mib live_mib ws_mib idle_mib cleared_mib dropped_mib "
          "hits cached pair_vs_before full_vs_before wins").split()
CASES = [(2048, 2), (8192, 2), (32768, 1), (32768, 2), (32768, 8),
         (32768, 32768), (65536, 0), (131072, 0), (131072, 1)]


def plan():
    for turn in range(5):
        for n, keys in CASES if turn % 2 else CASES[::-1]:
            for mode in MODES if turn % 2 else MODES[::-1]:
                tags = TAGS if n >= 65536 else TAGS[2:]
                off = int(mode == "off")
                order = tags if off == 0 else tags[::-1]
                i = turn % len(order)
                for pos, tag in enumerate(order[i:] + order[:i]):
                    yield turn, pos, tag, off, n, keys, int(turn == 4)


def measure(build, out, cpu):
    pin(cpu)
    out.mkdir()
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert sha == digest(build / (name + ".exe"))
    with (out / "pool_waves.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(RAW)
        for key in plan():
            turn, pos, tag, off, n, keys, obs = key
            exe = build / (tag + ("_off.exe" if off else "_on.exe"))
            rows = subprocess.check_output([exe, str(n), str(keys), str(obs)], text=True, timeout=120)
            a, b, c, trim = csv.reader(rows.splitlines())
            assert trim[0] == "trim"
            for wave, r in enumerate([a, b, c]):
                assert list(map(int, r[:5])) == [off, n, keys, obs, wave]
                w.writerow([turn, pos, tag, *r, *trim[1:]])
            if not off and not pos:
                f.flush()
                print("turn", turn, "owners", n, "limits", keys, flush=True)


def check(path, save=False):
    data = {}
    with (path / "pool_waves.csv").open(newline="") as f:
        it = csv.reader(f)
        assert next(it) == RAW
        for key in plan():
            turn, pos, tag, off, n, keys, obs = key
            prev = None
            for wave in range(3):
                row = next(it)
                assert row[:8] == list(map(str, [*key, wave]))
                v = {k: int(x) for k, x in zip(RAW, row, strict=True) if k != "tag"}
                assert min(v[k] for k in ("create", "write", "destroy", "p99x64")) > 0
                if keys:
                    assert (v["hits"], v["misses"], v["cached"]) == (wave * n, n, n)
                    assert v["mapped"] == (n << 22) and v["accessible"] == n * 4032
                elif tag in ("before", "after"):
                    # A large second wave may retain more if Windows reports
                    # headroom. Preserve replay of the fixed-budget images.
                    assert v["hits"] == (prev["hits"] + prev["cached"] if prev else 0)
                    allowed = {min(n, 65537)}
                    if wave:
                        allowed.add(min(n, 131073))
                    assert v["cached"] in allowed and v["mapped"] == v["cached"] << 22
                    assert v["accessible"] == v["cached"] * 4032
                    assert v["hits"] + v["misses"] == n * (wave + 1)
                if not obs:
                    assert v["live"] == v["ws"] == v["idle"] == 0
                if prev:
                    assert all(prev[k] == v[k] for k in ("setup", "trim", "cleared", "dropped", "metadata"))
                v["pair"] = v["create"] + v["destroy"]
                v["full"] = v["pair"] + v["write"]
                v["wave_hits"] = v["hits"] - (prev["hits"] if prev else 0)
                data[n, keys, tag, turn, off, wave] = v
                prev = v
        assert next(it, None) is None

    rows = [FIELDS]
    for n, keys in CASES:
        for tag in (TAGS if n >= 65536 else TAGS[2:]):
            for warm, waves in enumerate(([0], [1, 2])):
                def samples(label, turns, phases):
                    return [data[n, keys, label, t, off, w] for t in turns for off in range(2) for w in phases]
                cur, ref = (samples(k, range(4), waves) for k in [tag, "before"])
                mem = samples(tag, [4], waves)
                def stat(k, group=cur, scale=n):
                    return round(median(r[k] for r in group) / scale, 3)
                def change(k):
                    return round(median(100 * (a[k] / b[k] - 1)
                                        for a, b in zip(cur, ref, strict=True)), 2)
                total = [sum(data[n, keys, tag, t, off, w]["full"] for w in range(3))
                         + sum(data[n, keys, tag, t, off, 0][k] for k in ("setup", "trim"))
                         for t in range(4) for off in range(2)]
                rows.append([n, keys, tag, warm, len(cur),
                             *(stat(k) for k in ("setup", "create", "destroy", "pair", "full")),
                             stat("p99x64", scale=64), stat("trim"), round(median(total)/(3*n), 3),
                             *(stat(k, mem, 2**20) for k in ("metadata", "live", "ws", "idle", "cleared", "dropped")),
                             stat("wave_hits", scale=1), stat("cached", scale=1), change("pair"), change("full"),
                             sum(a["pair"] < b["pair"] for a, b in zip(cur, ref, strict=True))])
    out = path / "pool_summary.csv"
    if save:
        with out.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(rows)
    with out.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, r)) for r in rows]
    print(len(data), "waves checked")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", type=Path)
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=4, type=Path, metavar=("G14", "G15", "BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    p.add_argument("--cpu", type=int, default=6)
    args = p.parse_args()
    if not __debug__:
        p.error("enable assertions")
    if args.prepare:
        prepare(args.directory, args.prepare, source="pool_waves.cpp")
    elif args.measure:
        measure(args.directory, args.measure, args.cpu)
        check(args.measure, True)
    else:
        check(args.directory)
