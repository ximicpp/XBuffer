"""MSVC x64. Serial paired bursts, independent lifetimes and fixed host allocation."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from compare import pin
from host_storage import TAGS, prepare
from review_stable import MODES, digest

PEAK = [(131072, 1)] * 3
CASES = {
    "sustained": PEAK + [(131072, 1)] * 2,
    "once": PEAK[:1],
    "boundary": [(65537, 1)] * 2 + [(65538, 1)] * 3,
    "partial": [(69632, 1)] * 5,
    "cap": [(147456, 1)] * 4,
    "edge": PEAK + [(131071, 1), (130816, 1), (130816, 1)],
    "half": PEAK + [(65536, 1)] * 3,
    "drop": PEAK + [(4096, 16), (4096, 240), (1024, 8192), (65536, 1)],
    "tiny": PEAK + [(2, 1048576), (2, 3145728)],
    "trim": PEAK + [(0, 1), (131072, 1)],
}
PREFIXES = {"two": PEAK[:2], "three": PEAK}
# One owner stays in the hot entry. Sweep the groups of spares on
# either side of the lookahead and batch boundaries after priming.
WIDTHS = {f"width_{n}": [(n, 1), (n, 262144 // n)]
          for n in (2, 5, 6, 31, 32, 33, 34, 64, 65, 66, 128, 129, 130, 1024, 4096)}
RAW = ("case turn position tag wave off owners loops create write destroy trim hits misses "
       "cached open mapped live ws idle idle_ws").split()
SUMMARY = ("case wave tag owners loops samples hits misses cached open_mib live_mib "
           "ws_mib idle_mib idle_ws_mib create_ns write_ns destroy_ns pair_ns full_ns "
           "trim_ms pair_change full_change wins").split()
TOTAL = "case tag samples owners work_and_trim_ms ns_per_owner total_change wins".split()


def rounds(case):
    return 4 if case == "sustained" or case in PREFIXES or case in WIDTHS else 2


def plan(cases):
    for turn in range(4):
        for case in (list(cases) if turn % 2 else list(cases)[::-1]):
            tags = TAGS if case == "sustained" else TAGS[2:]
            if turn >= rounds(case):
                continue
            for mode in (MODES if turn % 2 else MODES[::-1]):
                seq = tags if mode == "on" else tags[::-1]
                start = turn % len(seq)
                for pos, tag in enumerate(seq[start:] + seq[:start]):
                    yield case, turn, pos, tag, int(mode == "off")


def measure(build, out, cpu, cases):
    pin(cpu)
    out.mkdir()
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert sha == digest(build / (name + ".exe"))
    with (out / "demand.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(RAW)
        for case, turn, pos, tag, off in plan(cases):
            exe = build / (tag + ("_off.exe" if off else "_on.exe"))
            args = [str(v) for step in cases[case] for v in step]
            text = subprocess.check_output([exe, *args], text=True, timeout=120)
            for wave, (row, pair) in enumerate(zip(csv.reader(text.splitlines()), cases[case] + [(0, 1)], strict=True)):
                assert list(map(int, row[:3])) == [off, *pair]
                w.writerow([case, turn, pos, tag, wave, *row])
            if not pos:
                print(turn, case, off, flush=True)
                f.flush()


def check(out, cases, save=False, *, adaptive_before=False):
    data, totals = {}, {}
    with (out / "demand.csv").open(newline="") as f:
        it = csv.reader(f)
        assert next(it) == RAW
        for case, turn, pos, tag, off in plan(cases):
            total = 0
            prev = 0
            for wave, (n, loops) in enumerate(cases[case] + [(0, 1)]):
                row = next(it)
                assert row[:8] == list(map(str, [case, turn, pos, tag, wave, off, n, loops]))
                r = {k: int(v) for k, v in zip(RAW, row, strict=True) if k not in ("case", "tag")}
                if not n:
                    assert not (r["cached"] or r["mapped"] or r["open"])
                    assert not (r["hits"] or r["misses"] or r["write"] or r["create"] or r["destroy"])
                else:
                    assert min(r[k] for k in ("create", "write", "destroy")) > 0
                    if tag != "slot":
                        assert r["hits"] + r["misses"] == n * loops
                        assert r["cached"] * 4096 == r["open"]
                        assert r["cached"] << 22 == r["mapped"]
                        adaptive = tag == "after" or (tag == "before" and adaptive_before)
                        ceiling = 131073 if adaptive else 65537
                        assert 1 <= r["cached"] <= ceiling
                        if loops == 1:
                            assert r["hits"] == min(prev, n), (case, tag, wave, r, prev)
                        if not prev:
                            assert r["cached"] == min(65537, n)
                        if case in WIDTHS:
                            assert r["cached"] == n and r["misses"] == (0 if wave else n)
                        if case in PREFIXES or case in ("sustained", "boundary", "partial", "cap", "once"):
                            expected = min(ceiling if wave else 65537, n)
                            assert r["cached"] == expected, (case, tag, wave, r, expected)
                        if adaptive and case in ("half", "edge", "drop", "tiny") and wave >= 2:
                            assert r["misses"] == 0 or (case == "drop" and n == 65536)
                            if wave >= 3 and n <= prev:
                                # A smaller working set should retire surplus gradually.
                                assert n <= r["cached"] <= prev
                                if case == "half":
                                    assert 0 < prev - r["cached"] <= 1 + n // 128
                                if loops > 1:
                                    assert r["cached"] < prev
                                    if (case == "tiny" and wave == 4) or (case == "drop" and wave == 5):
                                        assert r["cached"] <= 65537
                    else:
                        assert r["cached"] == r["hits"] == r["misses"] == 0
                prev = r["cached"]
                r["pair"] = r["create"] + r["destroy"]
                r["full"] = r["pair"] + r["write"]
                total += r["full"] + r["trim"]
                data[case, tag, turn, off, wave] = r
            totals[case, tag, turn, off] = total
        assert next(it, None) is None

    def compare(a, b):
        return round(median(100 * (x/y - 1) for x, y in zip(a, b, strict=True)), 3) if min(b) else 0

    def wins(a, b):
        return sum(x < y for x, y in zip(a, b, strict=True))

    summary, overall = [SUMMARY], [TOTAL]
    for case, profile in cases.items():
        tags = TAGS if case == "sustained" else TAGS[2:]
        pairs = [(i, m) for i in range(rounds(case)) for m in (0, 1)]
        count = sum(n * loops for n, loops in profile)
        for tag in tags:
            a, b = ([totals[case, k, i, m] for i, m in pairs] for k in (tag, "before"))
            overall.append([case, tag, len(a), count, round(median(a)/1e6, 3), round(median(a)/count, 3),
                            compare(a, b), wins(a, b)])
            for wave, (n, loops) in enumerate(profile + [(0, 1)]):
                def values(field, label=tag):
                    return [data[case, label, i, m, wave][field] for i, m in pairs]
                def mid(field, div=1):
                    return round(median(values(field))/div, 3)
                summary.append([case, wave, tag, n, loops, len(pairs),
                                *(mid(f) for f in ("hits", "misses", "cached")),
                                *(mid(f, 2**20) for f in ("open", "live", "ws", "idle", "idle_ws")),
                                *(mid(f, max(n * loops, 1)) for f in ("create", "write", "destroy", "pair", "full")),
                                mid("trim", 1e6),
                                *(compare(values(f), values(f, "before")) for f in ("pair", "full")),
                                wins(values("pair"), values("pair", "before"))])
    for name, rows in [("demand_summary", summary), ("demand_total", overall)]:
        file = out / (name + ".csv")
        if save:
            with file.open("x", newline="") as f:
                csv.writer(f, lineterminator="\n").writerows(rows)
        with file.open(newline="") as f:
            assert list(csv.reader(f)) == [list(map(str, r)) for r in rows]
    print(len(data), "phases and", len(totals), "process totals verified")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", type=Path)
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=4, type=Path, metavar=("G14", "G15", "BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    p.add_argument("--cpu", type=int, default=6)
    profile = p.add_mutually_exclusive_group()
    profile.add_argument("--prefixes", action="store_true", help="time separate two- and three-wave runs through trim")
    profile.add_argument("--widths", action="store_true", help="sweep small repeat widths around spare groups")
    p.add_argument("--adaptive-before", action="store_true", help="require both G16 builds to use the second budget")
    a = p.parse_args()
    cases = PREFIXES if a.prefixes else WIDTHS if a.widths else CASES
    if not __debug__:
        p.error("enable assertions")
    if a.prepare:
        prepare(a.directory, a.prepare, source="demand_waves.cpp")
    elif a.measure:
        measure(a.directory, a.measure, a.cpu, cases)
        check(a.measure, cases, True, adaptive_before=a.adaptive_before)
    else:
        check(a.directory, cases, adaptive_before=a.adaptive_before)
