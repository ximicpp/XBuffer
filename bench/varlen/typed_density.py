"""Win64 mass and vector controls. Use fresh directories in an x64 developer shell."""
import argparse
import csv
import json
from pathlib import Path
import re
from statistics import median
import subprocess

from compare import pin
from review_stable import HERE, MODES, PADS, digest

# Every row uses the original mass.cpp and host_storage.cpp workloads.
# Compare equal maxima AND the cost of preserving the larger contract.
DEFAULT = 4194240
TAGS = {"slot": ("g14", 0), "prior": ("g16", 0), "default": ("g17", 0),
        "bound960": ("g16", 960), "small": ("g17", 960),
        "bound4032": ("g16", 4032), "page": ("g17", 4032)}
SIZES = (65536, 131072)
METRICS = "create destroy pair check full c99 d99 trim_ms".split()
PAIRS = [("prior", "default"), ("prior", "small"), ("prior", "page"),
         ("bound960", "small"), ("bound4032", "page"),
         ("slot", "default"), ("slot", "small"), ("slot", "page")]
RAW = "n mode pad turn position tag wave".split() + METRICS
MEM = ("n mode tag wave phase used logical mapped committed resident private working_set idle "
       "idle_map idle_commit hits misses slab_map").split()
VECTOR = ("mode tag wave host capacity moved create check destroy trim index private resident peak idle trimmed").split()


def design(roots):
    if set(roots) in ({"g17", "g18"}, {"g18", "g19"}, {"g19", "g20"}, {"g20", "g21"}):
        old, current = sorted(roots)
        matched = {"prior": (old, 0), "default": (current, 0),
                   "bound960": (old, 960), "small": (current, 960),
                   "bound4032": (old, 4032), "page": (current, 4032)}
        return matched, [("prior", "default"), ("bound960", "small"), ("bound4032", "page")]
    assert set(roots) == {"g14", "g16", "g17"}
    return TAGS, PAIRS


def prepare(out, pads, roots):
    out.mkdir()
    manifest = {"images": {}, "headers": {k: {p.name: digest(p) for p in v.glob("xbuffer*.hpp")}
                                         for k, v in roots.items()}}
    tags, _ = design(roots)
    for tag, (version, cap) in tags.items():
        for kind, source in (("mass", "mass.cpp"), ("host", "host_storage.cpp")):
            path = out / f"{kind}_{tag}.cpp"
            text = (HERE / source).read_text(encoding="utf8")
            if cap:
                if version in ("g17", "g18", "g19", "g20", "g21"):
                    text = text.replace("using B = XBuffer<Small>;",
                                        "template<> inline constexpr std::size_t "
                                        f"xbuffer::default_maximum_capacity<Small> = {cap};\n"
                                        "using B = XBuffer<Small>;")
                    assert text.count("default_maximum_capacity<Small>") == 1
                else:
                    # Only replace the selected Stable factory. The
                    # legacy branches in mass.cpp have different callers.
                    pattern = r"B::create\(256, stable\(\w+\)\) : B::create\(\);"
                    text, sites = re.subn(pattern, lambda m: m[0].replace(
                        "B::create();", f"B::create({cap}, stable({cap}));"), text)
                    assert sites == 1
            path.write_text(text, encoding="utf8")
            for mode in MODES:
                flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0",
                                                       "/DXBUFFER_NO_EXCEPTIONS=1"]
                flag = "/DDENSITY_SLOT" if tag == "slot" else "/DDENSITY_STABLE"
                stem = f"{kind}_{tag}_{mode}"
                subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor",
                                "/permissive-", "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, flag,
                                "/I" + str(roots[version]), "/Fo:" + stem + ".obj", path], cwd=out, check=True)
                offsets = set()
                for pad in (PADS if kind == "mass" else (0,)):
                    exe = f"{stem}_{pad}.exe"
                    extra = ["/INCLUDE:pad", pads / f"pad{pad}.obj"] if pad else []
                    subprocess.run(["link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra,
                                    stem + ".obj"], cwd=out, check=True)
                    lines = (out / (exe + ".map")).read_text(errors="replace")
                    offset = int(re.search(r"^ 0001:\w+\s+main\s+([0-9a-fA-F]{16}) f", lines, re.M)[1], 16) % 64
                    assert offset not in offsets
                    offsets.add(offset)
                    manifest["images"][exe] = [digest(out / exe), offset]
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2))


def schedule(tags=TAGS, reverse=False):
    for n in SIZES:
        for i, pad in enumerate(PADS):
            for mode in (MODES if i % 2 else MODES[::-1]):
                order = list(tags)
                k = (i + 4 * (mode == "off")) % len(order)
                order = order[k:] + order[:k]
                if reverse:
                    order.reverse()
                for turn in range(2):
                    for pos, tag in enumerate(order if not turn else reversed(order)):
                        yield [n, mode, pad, turn, pos, tag]


def measure(build, out, reverse=False):
    pin(6)
    meta = json.loads((build / "manifest.json").read_text())
    if reverse:
        meta["reverse"] = True
    tags, _ = design(meta["headers"])
    for exe, (sha, _) in meta["images"].items():
        assert sha == digest(build / exe)
    out.mkdir()
    (out / "manifest.json").write_text(json.dumps(meta, indent=2))

    def run(kind, tag, mode, pad, *args):
        img = build / f"{kind}_{tag}_{mode}_{pad}.exe"
        return list(csv.reader(subprocess.check_output([img, *map(str, args)], text=True).splitlines()))

    with (out / "times.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(RAW)
        for key in schedule(tags, reverse):
            n, mode, pad, turn, pos, tag = key
            rows = run("mass", tag, mode, pad, n, 0, 3, 0)
            assert rows[0][-1] == str(int(mode == "off")) and rows[-1][0] == "trim"
            for i in range(3):
                work, timing = rows[1 + i * 2:3 + i * 2]
                assert work[:2] == ["work", str(i)] and timing[:2] == ["time", str(i)]
                assert int(timing[6]) == n * 72
                c, d, c99, d99 = map(float, timing[2:6])
                w.writerow([*key, i, c, d, c + d, *work[2:], c99, d99, int(rows[-1][1]) / 1e6])
            if not pos:
                f.flush()
                print(n, mode, pad, turn, flush=True)
    with (out / "memory.csv").open("x", newline="") as f, (out / "host.csv").open("x", newline="") as g:
        w, h = (csv.writer(x, lineterminator="\n") for x in (f, g))
        w.writerow(MEM)
        h.writerow(VECTOR)
        for mode in MODES:
            for tag in tags:
                for n in SIZES:
                    for r in run("mass", tag, mode, 0, n, 0, 3, 1):
                        if r[0] == "mem":
                            w.writerow([n, mode, tag, *r[1:]])
                for r in run("host", tag, mode, 0, SIZES[0], 0, 1, 1):
                    assert r[:5] == [str(int(mode == "off")), str(SIZES[0]), "0", "1", "1"]
                    h.writerow([mode, tag, *r[5:]])
    check(out, True)


def check(out, save=False):
    meta = json.loads((out / "manifest.json").read_text())
    tags, pairs = design(meta["headers"])

    def read(f):
        with (out / f).open(newline="") as fp:
            return list(csv.reader(fp))

    def verify(f, table):
        if save:
            with (out / f).open("x", newline="") as fp:
                csv.writer(fp, lineterminator="\n").writerows(table)
        assert read(f) == [list(map(str, r)) for r in table]

    rows = iter(read("times.csv"))
    assert next(rows) == RAW
    data = {}
    for key in schedule(tags, meta.get("reverse", False)):
        n, mode, pad, turn, _, tag = key
        for wave in range(3):
            row = next(rows)
            assert row[:7] == list(map(str, [*key, wave]))
            values = list(map(float, row[7:]))
            c, d, pair, work, full, *_ = values
            assert min(values) > 0 and c + d == pair and abs(pair + work - full) < .001
            data[n, mode, pad, turn, tag, wave] = dict(zip(METRICS, values, strict=True))
    assert next(rows, None) is None
    table = ["n wave control candidate metric ref value paired_pct wins pairs off_pct on_pct".split()]
    for size in SIZES:
        for wave in range(3):
            for base, tag in pairs:
                for metric in METRICS:
                    def sample(t):
                        return [data[size, m, p, r, t, wave][metric] for m in MODES for p in PADS for r in range(2)]
                    a, b = sample(base), sample(tag)
                    ratios = [100 * (y / x - 1) for x, y in zip(a, b)]
                    table.append([size, wave, base, tag, metric, round(median(a), 4), round(median(b), 4),
                                  round(median(ratios), 3), sum(v < 0 for v in ratios), len(ratios),
                                  round(median(ratios[:8]), 3), round(median(ratios[8:]), 3)])
    verify("comparison.csv", table)
    mem, hosts = iter(read("memory.csv")), iter(read("host.csv"))
    assert next(mem) == MEM and next(hosts) == VECTOR
    for mode in MODES:
        for tag, (_, cap) in tags.items():
            for n in SIZES:
                for cycle, phase in ([(i, p) for i in range(3) for p in ("live", "idle")] + [(3, "trim")]):
                    row = dict(zip(MEM, next(mem), strict=True))
                    assert [row[k] for k in MEM[:5]] == list(map(str, [n, mode, tag, cycle, phase]))
                    if phase == "live":
                        assert int(row["used"]) == n * 72
                        if tag != "slot":
                            assert int(row["logical"]) == n * (cap or 4032)
                            # On saturation, a partially retained reservation
                            # owns its counter page and an unissued commit tail.
                            # Verify these explicitly, including the extra span.
                            excess = int(row["committed"]) - n * (cap + 64 if cap else 4096)
                            extra = int(row["mapped"]) - n * ((cap or DEFAULT) + 64)
                            if n == 131072 and cycle and cap == 4032:
                                assert extra % (4 << 20) == 0 and 0 <= extra <= cycle * (4 << 20)
                                assert 0 <= excess <= min(extra, cycle * 32 * 4096) and excess % 4096 == 0
                            else:
                                assert excess == 0
                                if n == 131072 and not cap:
                                    assert 0 <= extra <= cycle * (64 << 20) and extra % (4 << 20) == 0
                                else:
                                    assert extra == 0
                    if phase == "trim" and tag != "slot":
                        assert all(int(row[k]) == 0 for k in ("idle", "committed", "mapped"))
            for i in range(3):
                row = dict(zip(VECTOR, next(hosts), strict=True))
                assert [row[k] for k in VECTOR[:3]] == [mode, tag, str(i)]
                assert int(row["capacity"]) == SIZES[0] and not int(row["moved"])
                # Working set includes shared pages. Only private commit
                # can be directly compared with the process commit peak.
                assert int(row["peak"]) >= int(row["private"]) > 0 and int(row["resident"]) > 0
    assert next(mem, None) is None and next(hosts, None) is None
    print(len(data), "waves verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--prepare", type=Path, nargs=4, metavar=("PADS", "G14", "G16", "G17"))
    group.add_argument("--prepare-pair", type=Path, nargs=3, metavar=("PADS", "G17", "G18"))
    group.add_argument("--prepare-g19", type=Path, nargs=3, metavar=("PADS", "G18", "G19"))
    group.add_argument("--prepare-g20", type=Path, nargs=3, metavar=("PADS", "G19", "G20"))
    group.add_argument("--prepare-g21", type=Path, nargs=3, metavar=("PADS", "G20", "G21"))
    group.add_argument("--measure", type=Path)
    group.add_argument("--check", action="store_true")
    parser.add_argument("--reverse", action="store_true", help="Reverse each timed group in a second run")
    args = parser.parse_args()
    if args.reverse and not args.measure:
        parser.error("--reverse requires --measure")
    if not __debug__:
        parser.error("enable assertions")
    if args.prepare:
        pads, *roots = [p.resolve() for p in args.prepare]
        prepare(args.path.resolve(), pads, dict(zip(("g14", "g16", "g17"), roots, strict=True)))
    elif args.prepare_pair or args.prepare_g19 or args.prepare_g20 or args.prepare_g21:
        config = args.prepare_pair or args.prepare_g19 or args.prepare_g20 or args.prepare_g21
        pads, old, current = [p.resolve() for p in config]
        version = 21 if args.prepare_g21 else 20 if args.prepare_g20 else 19 if args.prepare_g19 else 18
        roots = {f"g{version - 1}": old, f"g{version}": current}
        prepare(args.path.resolve(), pads, roots)
    elif args.measure:
        measure(args.path, args.measure, args.reverse)
    else:
        check(args.path)
