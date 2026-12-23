"""Paired MSVC measurements for the public API shared by main and G13/G14."""
import argparse
import csv
import itertools
import json
from pathlib import Path
import re
from statistics import median
import subprocess

import compare
import review_stable as fixed

HERE = Path(__file__).resolve().parent
SLOTS = ("main", "g13", "g14")
STABLE = SLOTS[1:]
GROUPS = {"slot": SLOTS, "stable": STABLE}
CASES = {"common": 21, "ordinary": 8, "integers": 5}


def name(policy, suite, tag, mode, pad):
    return f"{policy}_{suite}_{tag}_{mode}_{pad}.exe"


def adapt(build, suite):
    # Compile the very same callers with only the owner creation policy
    # changed. Keep the wire receive policy the same as the sender's.
    if suite == "ordinary":
        return HERE / "ordinary.cpp"
    source = HERE / ("varlen.cpp" if suite == "common" else "integers.cpp")
    body = source.read_text(encoding="utf8")
    cap = "stable(4 * 1024 * 1024 - 64)"
    body, count = re.subn(r"\b(B|P|Buffer)::create\((\w*)\)",
                          lambda m: f"{m[1]}::create({m[2] or '4096'}, {cap})", body)
    assert count == (11 if suite == "common" else 4)
    body = body.replace("B::try_load(wire.value())", f"B::try_load(wire.value(), {cap})")
    path = build / ("fixed_" + suite + ".cpp")
    path.write_text(body, encoding="utf8")
    return path


def prepare(build, roots):
    build.mkdir()
    meta = {"images": {}, "headers": {}, "work": {}, "traces": {}}

    def run(*args):
        subprocess.run(args, cwd=build, check=True)

    for pad in fixed.PADS[1:]:
        path = build / f"pad{pad}.cpp"
        path.write_text('#include <intrin.h>\nextern "C" void pad() {\n' +
                        '__nop();\n' * (pad - 1) + '}\n', encoding="utf8")
        run("cl", "/nologo", "/c", "/MT", "/GS-", "/O2", "/Gy-", path)
    headers = dict(zip(SLOTS, roots, strict=True))
    for tag, root in headers.items():
        meta["headers"][tag] = {f.name: fixed.digest(f) for f in root.glob("xbuffer*.hpp")}
    for policy, tags in GROUPS.items():
        for suite, cases in CASES.items():
            stable = policy == "stable"
            source = adapt(build, suite) if stable else HERE / (suite + ".cpp")
            for mode, tag in itertools.product(fixed.MODES, tags):
                flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
                if stable:
                    flags.extend(["/DTEST_STABLE=1", "/DXBUFFER_BENCH_COMMON=1"])
                obj = f"{policy}_{suite}_{tag}_{mode}.obj"
                run("cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                    "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + str(headers[tag].resolve()), "/Fo:" + obj, source)
                offsets = set()
                for pad in fixed.PADS:
                    exe = name(policy, suite, tag, mode, pad)
                    extra = ["/INCLUDE:pad", f"pad{pad}.obj"] if pad else []
                    run("link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra, obj)
                    text = (build / (exe + ".map")).read_text(errors="replace")
                    addr = int(re.search(r"^ 0001:\w+\s+main\s+([0-9a-fA-F]{16}) f", text, re.M)[1], 16) % 64
                    offsets.add(addr)
                    meta["images"][exe] = [fixed.digest(build / exe), addr]
                    r = compare.run(build / exe, 0)
                    assert r["no_exceptions"] == int(mode == "off") and len(r["timings"]) == cases
                    sig = compare.signature(r)[1]
                    assert meta["work"].setdefault(suite, sig) == sig
                    assert meta["traces"].setdefault(f"{policy}_{tag}_{mode}_{suite}", r["traces"]) == r["traces"]
                assert len(offsets) == 4
    (build / "manifest.json").write_text(json.dumps(meta, indent=2))


def order(policy, turn, index):
    orders = list(itertools.permutations(GROUPS[policy]))
    return orders[(turn + index) % len(orders)]


def run_timed(build, out, cpu, ms):
    compare.pin(cpu)
    meta = json.loads((build / "manifest.json").read_text())
    for exe, (digest, _) in meta["images"].items():
        assert fixed.digest(build / exe) == digest
    out.mkdir()
    records = []
    for turn in range(6):
        for index, pad in enumerate(fixed.PADS):
            for mode in (fixed.MODES if (turn + index) % 2 else fixed.MODES[::-1]):
                for suite, policy in itertools.product(CASES, GROUPS):
                    for tag in order(policy, turn, index):
                        exe = name(policy, suite, tag, mode, pad)
                        assert exe in meta["images"]
                        r = compare.run(build / exe, ms)
                        records.append([turn, pad, mode, suite, policy, tag, r])
            print(turn, pad, flush=True)
    path = out / "raw.json"
    path.write_text(json.dumps(dict(cpu=cpu, ms=ms, manifest=meta, records=records)))
    summarize(path, out)


def summarize(path, out):
    data = json.loads(path.read_text())
    groups = {}
    for turn, pad, mode, suite, policy, tag, r in data["records"]:
        assert r["no_exceptions"] == int(mode == "off")
        assert mode in fixed.MODES and suite in CASES
        assert compare.signature(r)[1] == data["manifest"]["work"][suite]
        assert len(r["timings"]) == CASES[suite]
        for case, (elapsed, reps, batch, _) in r["timings"].items():
            assert elapsed >= data["ms"] * 1000000 and reps > 0 and batch > 0
            samples = groups.setdefault((mode, suite, policy, case), {}).setdefault((turn, pad), {})
            assert tag not in samples
            samples[tag] = compare.ns(r, case)
    assert len(groups) == len(fixed.MODES) * sum(CASES.values()) * len(GROUPS)
    with (out / "summary.csv").open("w", newline="") as f, (out / "pairs.csv").open("w", newline="") as g:
        w, raw = [csv.writer(p, lineterminator="\n") for p in (f, g)]
        prefix = "mode suite policy case "
        candidate = SLOTS[-1]
        w.writerow((prefix + f"baseline ref_ns {candidate}_ns paired_pct wins n ref_spread_pct {candidate}_spread_pct "
                    f"pad0_pct pad1_pct pad16_pct pad32_pct {candidate}_million_per_s").split())
        raw.writerow((prefix + "turn pad order").split() + [t + "_ns" for t in SLOTS])
        for key, samples in sorted(groups.items()):
            policy = key[2]
            assert len(samples) == 24
            for turn, pad in itertools.product(range(6), fixed.PADS):
                sample = samples[turn, pad]
                assert tuple(sample) == order(policy, turn, fixed.PADS.index(pad))
                raw.writerow([*key, turn, pad, "-".join(sample), *(sample.get(t, "") for t in SLOTS)])
            for tag in GROUPS[policy][:-1]:
                a, b = [[v[t] for v in samples.values()] for t in (tag, candidate)]
                ratios = [100 * (y / x - 1) for x, y in zip(a, b, strict=True)]

                def placements(v):
                    return [median(x for x, (_, p) in zip(v, samples, strict=True) if p == pad)
                            for pad in fixed.PADS]

                def spread(v):
                    m = placements(v)
                    return 100 * (max(m) / min(m) - 1)

                fields = [median(a), median(b), median(ratios), sum(v < 0 for v in ratios), len(ratios),
                          spread(a), spread(b), *placements(ratios), 1000 / median(b)]
                w.writerow([*key, tag, *(round(x, 5) for x in fields)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", type=Path, nargs=3, metavar=("MAIN", "G13", "G14"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--replay", type=Path)
    parser.add_argument("--ms", type=int, default=12)
    parser.add_argument("--cpu", type=int, default=6)
    labels = parser.add_mutually_exclusive_group()
    labels.add_argument("--g15", action="store_true", help="Use main, G14 and G15 roots and labels")
    labels.add_argument("--g16", action="store_true", help="Compare main, G15 and G16 defaults")
    labels.add_argument("--g17", action="store_true", help="Compare G15, G16 and G17 defaults")
    labels.add_argument("--g18", action="store_true", help="Compare G16, G17 and G18 defaults")
    labels.add_argument("--g19", action="store_true", help="Compare G17, G18 and G19 defaults")
    labels.add_argument("--g20", action="store_true", help="Compare G18, G19 and G20 defaults")
    labels.add_argument("--g21", action="store_true", help="Compare G19, G20 and G21 defaults")
    labels.add_argument("--g16-pair", action="store_true", help="Compare G15, previous G16 and current G16 defaults")
    args = parser.parse_args()
    if args.g15:
        SLOTS = ("main", "g14", "g15")
        GROUPS = {"default": SLOTS, "stable": SLOTS[1:]}
    if args.g16:
        SLOTS = ("main", "g15", "g16")
        GROUPS = {"default": SLOTS}
    if args.g17:
        SLOTS = ("g15", "g16", "g17")
        GROUPS = {"default": SLOTS}
    if args.g18:
        SLOTS = ("g16", "g17", "g18")
        GROUPS = {"default": SLOTS}
    if args.g19:
        SLOTS = ("g17", "g18", "g19")
        GROUPS = {"default": SLOTS}
    if args.g20:
        SLOTS = ("g18", "g19", "g20")
        GROUPS = {"default": SLOTS}
    if args.g21:
        SLOTS = ("g19", "g20", "g21")
        GROUPS = {"default": SLOTS}
    if args.g16_pair:
        SLOTS = ("g15", "previous", "g16")
        GROUPS = {"default": SLOTS}
    if not __debug__ or args.ms < 1:
        parser.error("use positive times and enable assertions")
    if args.prepare:
        prepare(args.directory.resolve(), args.prepare)
    elif args.measure:
        run_timed(args.directory.resolve(), args.measure, args.cpu, args.ms)
    else:
        args.replay.mkdir()
        summarize(args.directory / "raw.json", args.replay)
