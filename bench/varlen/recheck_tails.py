"""Independent exception-on tail repeat. Reuse the two skew build manifests."""
import csv
import hashlib
from itertools import permutations
import json
from pathlib import Path
import re
from statistics import median
import subprocess
import sys

from review_stable import digest, pin, PADS, rows
from measure_tails import METRICS, CASES

TAGS = ("g15", "prior", "revised")
N = 2048
COLS = ["block", "order", "pad", "tag", "case", "n", "growth", *METRICS]


def plan():
    for block in range(2):
        for turn, order in enumerate(permutations(TAGS)):
            for i in range(4):
                pad = PADS[(i + turn + block) % len(PADS)]
                for tag in order if block == 0 else order[::-1]:
                    yield block, turn, pad, tag


def run(before, after, out):
    out.mkdir()
    pin(6)
    builds = {"g15": (after, "g9"), "prior": (before, "next"), "revised": (after, "next")}
    with (out / "triple_tails.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(COLS)
        for block, turn, pad, tag in plan():
            build, name = builds[tag]
            exe = build / f"skew_{name}_on_{pad}.exe"
            manifest = json.loads((build / "manifest.json").read_text())
            assert digest(exe) == manifest["images"][exe.name][0]
            for r in rows(exe, "skew", N):
                assert r[0] == "time" and r[1] in ("0", "1") and r[2] in ("0", "1") and len(r) == 11
                case = ("skew" if int(r[1]) else "even") + ("_cold" if int(r[2]) else "_warm")
                w.writerow([block, turn, pad, tag, case, r[3], r[7], *r[4:7], *r[8:]])
            if tag == "revised" and pad == 0:
                f.flush()
                print(block, turn, flush=True)


def placement(before, after, out):
    """Describe the timed images without recompiling them."""
    with (out / "triple_tails.csv").open(newline="") as f:
        warm = [r for r in csv.DictReader(f) if r["case"] == "skew_warm"]
    with (out / "placement.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("tag pad symbol start bytes instructions normalized_sha256 p50_ns p99_ns".split())
        for tag, folder, stem in (("g15", after, "g9"), ("prior", before, "next"), ("revised", after, "next")):
            for pad in PADS:
                times = [r for r in warm if r["pad"] == str(pad) and r["tag"] == tag]
                exe = folder / f"skew_{stem}_on_{pad}.exe"
                text = Path(str(exe) + ".map").read_text(errors="replace")
                entries = re.findall(r"^ 0001:\w+\s+(\S+)\s+([0-9a-fA-F]{16}) f", text, re.M)
                functions = sorted((int(addr, 16), name) for name, addr in entries)
                for label, sym in (("append", "?append@?$XRef@VXString"), ("batch", "?batch@@")):
                    a = next((addr for addr, name in functions if name.startswith(sym)), None)
                    if a is None and label == "append":
                        # An inlined fast path belongs to batch. Identify the
                        # remaining fallback separately from older append bodies.
                        label = "append_other"
                        a = next(addr for addr, name in functions if name.startswith("?append_other@?$XRef@VXString"))
                    assert a is not None
                    b = next(addr for addr, _ in functions if addr > a)
                    code = subprocess.check_output(["dumpbin", "/nologo", "/disasm:nobytes",
                                                    f"/range:{hex(a)},{hex(b - 1)}", exe],
                                                   text=True, errors="replace")
                    decoded = re.findall(r"^  [0-9A-F]{16}: (.*)$", code, re.M)
                    lines = [re.sub(r"[0-9A-F]{16}h?", "<addr>", x.strip()) for x in decoded
                             if x.strip() != "int         3"]
                    assert len(lines) > 20
                    signature = hashlib.sha256("\n".join(lines).encode()).hexdigest()
                    w.writerow([tag, pad, label, hex(a), b - a, len(lines), signature,
                                *(median(int(r[k]) for r in times) for k in ("p50", "p99"))])


def check(out, save=False):
    records = {}
    work = {}
    with (out / "triple_tails.csv").open(newline="") as f:
        it = csv.reader(f)
        assert next(it) == COLS
        for block, turn, pad, tag in plan():
            for _ in CASES:
                row = next(it)
                assert row[:4] == [str(block), str(turn), str(pad), tag]
                case = row[4]
                k = block, turn, pad, tag, case
                assert case in CASES and k not in records and int(row[5]) == N
                assert int(row[6]) > 0 and work.setdefault(case, row[6]) == row[6]
                v = list(map(int, row[7:]))
                assert len(v) == 6 and v[:3] == sorted(v[:3]) and v[3:] == sorted(v[3:]) and min(v) > 0
                records[k] = v
        assert next(it, None) is None
    outrows = []
    for ref in TAGS[:2]:
        for case in CASES:
            for i, metric in enumerate(METRICS):
                def sample(tag):
                    return [records[block, turn, pad, tag, case][i]
                            for block in range(2) for turn in range(6) for pad in PADS]
                a, b = sample(ref), sample("revised")
                change = [100 * (y / x - 1) for x, y in zip(a, b, strict=True)]
                outrows.append([ref, case, metric, median(a), median(b), round(median(change), 3),
                                sum(c < 0 for c in change), len(change),
                                round(median(change[:24]), 3), round(median(change[24:]), 3)])
    path = out / "triple_summary.csv"
    head = "reference case metric prior_ns revised_ns paired_pct wins pairs block0 block1".split()
    if save:
        with path.open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow(head)
            w.writerows(outrows)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [head, *[list(map(str, r)) for r in outrows]]
    with (out / "placement.csv").open(newline="") as f:
        items = list(csv.DictReader(f))
    assert len(items) == 24
    for sym in ("append", "batch"):
        for tag in TAGS:
            names = ("append", "append_other") if sym == "append" else ("batch",)
            group = [r for r in items if r["tag"] == tag and r["symbol"] in names]
            assert len({r["symbol"] for r in group}) == 1
            assert {int(r["pad"]) for r in group} == set(PADS)
            assert len({int(r["start"], 16) % 64 for r in group}) == len(PADS)
            for r in group:
                for metric in ("p50", "p99"):
                    times = [records[b, t, int(r["pad"]), tag, "skew_warm"][METRICS.index(metric)]
                             for b in range(2) for t in range(6)]
                    assert median(times) == float(r[metric + "_ns"])
    # Secondary grouping by actual position. Unlike the primary comparisons,
    # these observations did not necessarily run in adjacent processes.
    offsets = {(r["tag"], int(r["start"], 16) % 64): int(r["pad"]) for r in items if r["symbol"] == "batch"}
    for metric in ("p50", "p99"):
        delta = []
        for tag, addr in offsets:
            if tag != "prior":
                continue
            for b in range(2):
                for t in range(6):
                    x, y = [records[b, t, offsets[name, addr], name, "skew_warm"][METRICS.index(metric)]
                            for name in ("prior", "revised")]
                    delta.append(100 * (y / x - 1))
        print("Equal batch offset vs prior", metric, round(median(delta), 3), "%")
    print("144 exception-on skew processes and 48 tail summaries checked")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 4:
        sys.exit("usage: python recheck_tails.py PREVIOUS_BUILD REVISED_BUILD NEW_DIRECTORY")
    before, after, out = map(Path, sys.argv[1:])
    run(before, after, out)
    placement(before, after, out)
    check(out, save=True)
