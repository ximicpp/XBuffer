"""MSVC x64. Change relative function placement inside a single immutable object file."""
import argparse
import csv
from pathlib import Path
import random
import re
from statistics import median
import subprocess

from region_reuse import FIELDS, HERE, metrics, pin, trial

SITES = "az creatd create_u grow_u savd save_spb take_sma take_spb zz".split()
WIDTHS = (16, 32, 64, 128, 256)
FINE = "locak localb make_ctm move_fron page_sizd page_sizf popa proxy_touci releasea resize_logicam retire_ctm save_spb take_sma take_spb zz".split()
LABELS = "destroy create cache grow save take main".split()
CASE = (65536, 12, 0, 0)


def cases(fine):
    return [("ref", 0)] + [(name, n) for name in (FINE if fine else SITES)
                           for n in ((16,) if fine else WIDTHS)]


def order(fine):
    for turn in range(3 if fine else 2):
        shuffled = cases(fine)
        random.Random(914 + turn).shuffle(shuffled)
        for name, n in shuffled:
            yield turn, name, n


def addresses(path, inlined):
    text = path.read_text(errors="replace")
    take = "?take_slot@" if inlined else "?take_spare@"
    symbols = ("??1XUntyped", "?create@?$XBuffer", "?create_v@StableCache",
               "?grow_to@VirtualMemoryStorage", "?save_spare@", take, "main")
    result = []
    for prefix in symbols:
        match = re.search(r"^ 0001:\w+\s+" + re.escape(prefix) + r"\S*\s+([0-9a-fA-F]{16}) f", text, re.M)
        assert match, prefix
        result.append(int(match[1], 16) % 65536)
    return result


def measure(work, headers, fine, inlined):
    work.mkdir()
    code = '#include "region_reuse.cpp"\n#include <intrin.h>\n'
    for name, n in cases(fine)[1:]:
        code += f'__declspec(noinline) void {name}{n}() {{\n' + '__nop();\n' * (n - 4) + '}\n'
    (work / "relative.cpp").write_text(code)
    subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor",
                    "/permissive-", "/bigobj", "/O2", "/MT", "/DNDEBUG", "/FAcs", "/Faref_on.cod",
                    "/EHsc", "/I" + str(headers.resolve()), "/I" + str(HERE.resolve()),
                    "/Fo:ref_on.obj", "relative.cpp"], cwd=work, check=True)
    with (work / "positions.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["group", "size", *LABELS])
        for name, n in cases(fine):
            target = name + str(n)
            keep = ["/INCLUDE:?" + target + "@@YAXXZ"] if n else []
            subprocess.run(["link", "/NOLOGO", "/OPT:REF", "/OUT:" + target + ".exe",
                            "/MAP:" + target + ".map", *keep, "ref_on.obj"], cwd=work, check=True)
            w.writerow([name, n, *addresses(work / (target + ".map"), inlined)])
    check_positions(work, fine)
    pin(6)
    with (work / "relative.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["turn", "group", "size", *FIELDS.split()])
        for turn, name, n in order(fine):
            data = trial(work / f"{name}{n}.exe", CASE)
            metrics(data, CASE, "on")
            for row in data:
                w.writerow([turn, name, n, *row.values()])
            f.flush()


def check_positions(work, fine):
    with (work / "positions.csv").open(newline="") as f:
        positions = list(csv.DictReader(f))
    for (name, n), r in zip(cases(fine), positions, strict=True):
        assert (name, str(n)) == (r["group"], r["size"])
        pos = [int(r[k]) for k in LABELS]
        if not n:
            base = pos
        delta = [(a - b) % 65536 for a, b in zip(pos, base, strict=True)]
        assert set(delta) <= {0, n} and delta == sorted(delta) and delta[0] == 0 and delta[-1] == n


def replay(work, fine):
    check_positions(work, fine)
    with (work / "relative.csv").open(newline="") as f:
        data = list(csv.DictReader(f))
    samples = {key: [] for key in cases(fine)}
    index = 0
    for turn, name, n in order(fine):
        rows = data[index:index + CASE[1]]
        index += CASE[1]
        for r in rows:
            assert [r[k] for k in ("turn", "group", "size")] == [str(turn), name, str(n)]
            assert min(int(r["create_ns"]), int(r["destroy_ns"])) > 0
        metrics(rows, CASE, "on")
        samples[name, n].extend(rows[1:])
    assert len(data) == index
    print("Group, inserted bytes, median warm creation and destruction with integer access (ns)")
    for (name, n), rows in samples.items():
        times = [median(int(r[k]) / CASE[0] for r in rows) for k in ("create_ns", "destroy_ns")]
        print(name, n, *[round(t, 2) for t in times])
    print("Verified", index, "cycles")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--measure", type=Path, metavar="HEADERS")
    action.add_argument("--check", action="store_true")
    parser.add_argument("--fine", action="store_true", help="use additional sites with 16 bytes each")
    parser.add_argument("--inlined", action="store_true", help="use the take_slot landmark after inlining")
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.measure:
        measure(args.path.resolve(), args.measure, args.fine, args.inlined)
    replay(args.path, args.fine)
