"""MSVC x64. Compare default slots and stable owners in balanced link orders."""
import argparse
import csv
import itertools
import json
from pathlib import Path
from statistics import median
import subprocess

import compare
import review_g10
import review_stable as bench

TAGS = ("g10", "g11", "g12")
SUITES = ("varlen", "integers")


def prepare(build, roots):
    bench.prepare(build, roots, TAGS)
    meta = {"images": {}, "probes": {}}
    for mode in bench.MODES:
        flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
        for suite in SUITES:
            for tag in TAGS:
                stem = f"{suite}_{tag}_{mode}"
                obj = stem + ".obj"
                subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor",
                                "/permissive-", "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + tag,
                                "/Fo:" + obj, bench.HERE / (suite + ".cpp")], cwd=build, check=True)
                for pad in bench.PADS:
                    exe = f"{stem}_{pad}.exe"
                    extra = ["/INCLUDE:pad", f"pad{pad}.obj"] if pad else []
                    subprocess.run(["link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra, obj],
                                   cwd=build, check=True)
                    meta["images"][exe] = bench.digest(build / exe)
                    result = compare.run(build / exe, 0)
                    assert result["no_exceptions"] == int(mode == "off")
                    if suite == "varlen":
                        assert result["timings"]["reserve2048"][2:] == [16, 33112]
                        assert len(result["traces"]) == 4
                    key = suite + "_" + mode
                    signature = [*compare.signature(result), result["traces"]]
                    assert meta["probes"].setdefault(key, signature) == signature
    (build / "slots.json").write_text(json.dumps(meta, indent=2))


def measure(build, out, cpu, ms):
    compare.pin(cpu)
    meta = json.loads((build / "slots.json").read_text())
    assert len(meta["images"]) == len(SUITES) * len(TAGS) * len(bench.MODES) * len(bench.PADS)
    for name, digest in meta["images"].items():
        assert bench.digest(build / name) == digest
    out.mkdir()
    records, samples = [], {}
    orders = list(itertools.permutations(TAGS))
    for i in range(len(orders) * len(bench.PADS)):
        turn, index = divmod(i, len(bench.PADS))
        pad = bench.PADS[index]
        order = orders[(turn + index) % len(orders)]
        for mode in (bench.MODES if (turn + index) % 2 == 0 else bench.MODES[::-1]):
            for suite in SUITES:
                for tag in order:
                    exe = f"{suite}_{tag}_{mode}_{pad}.exe"
                    assert exe in meta["images"]
                    result = compare.run(build / exe, ms)
                    assert list(compare.signature(result)) == meta["probes"][suite + "_" + mode][:2]
                    records.append([i, pad, mode, suite, tag, result])
                    for case, (elapsed, reps, batch, checksum) in result["timings"].items():
                        assert elapsed >= ms * 1000000 and reps > 0
                        key = mode, suite, case, batch, checksum
                        samples.setdefault(key, {}).setdefault(tag, []).append(compare.ns(result, case))
        print("slots", i + 1, flush=True)
    (out / "raw.json").write_text(json.dumps(dict(cpu=cpu, ms=ms, manifest=meta, records=records)))
    with (out / "timings.csv").open("w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("exceptions suite case batch checksum pad g10_ns g11_ns g12_ns g11_vs_g10_pct "
                   "g12_vs_g10_pct g12_vs_g11_pct wins_vs_g11 ties pairs".split())
        for key, table in samples.items():
            for j, pad in enumerate((*bench.PADS, "all")):
                series = [table[t] if pad == "all" else table[t][j::len(bench.PADS)] for t in TAGS]
                assert all(len(v) == (24 if pad == "all" else 6) for v in series)
                a, b, c = series
                pct = [median(100 * (y / x - 1) for x, y in zip(u, v, strict=True))
                       for u, v in ((a, b), (a, c), (b, c))]
                w.writerow([*key, pad, *(round(median(v), 3) for v in series), *(round(v, 3) for v in pct),
                            sum(y < x for x, y in zip(b, c)), sum(y == x for x, y in zip(b, c)), len(b)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", type=Path, nargs=3, metavar=("G10", "G11", "G12"))
    action.add_argument("--slots", type=Path)
    action.add_argument("--stable", type=Path)
    parser.add_argument("--cpu", type=int, default=6)
    parser.add_argument("--ms", type=int, default=12)
    args = parser.parse_args()
    if not __debug__ or args.ms <= 0:
        parser.error("enable assertions and use a positive time per case")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    elif args.slots:
        measure(args.build.resolve(), args.slots, args.cpu, args.ms)
    else:
        review_g10.measure(args.build.resolve(), args.stable, args.cpu, TAGS)
