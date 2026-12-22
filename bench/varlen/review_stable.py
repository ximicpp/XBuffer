"""MSVC x64 paired check of the G9 workloads and cold/warm skew tails."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys

from compare import pin

HERE = Path(__file__).resolve().parent
TAGS = ("g9", "next")
MODES = ("off", "on")
PADS = (0, 1, 16, 32)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def rows(exe, suite, count):
    args = ["local"] if suite == "stable" else []
    data = subprocess.check_output([exe, *args, str(count)], text=True)
    return list(csv.reader(data.splitlines()))


def prepare(build, roots, tags=TAGS):
    build.mkdir()
    common = ["/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
              "/bigobj", "/O2", "/MT", "/DNDEBUG"]
    meta = {"headers": {}, "images": {}, "traces": {}}

    def run(*cmd):
        subprocess.run(cmd, cwd=build, check=True)

    for pad in PADS[1:]:
        src = build / f"pad{pad}.cpp"
        src.write_text('#include <intrin.h>\nextern "C" void pad() {\n' +
                       '__nop();\n' * (pad - 1) + '}\n', encoding="utf8")
        run("cl", "/nologo", "/c", "/MT", "/GS-", "/O2", "/Gy-", src)
    for tag, root in zip(tags, roots, strict=True):
        headers = build / tag
        headers.mkdir()
        for f in root.glob("xbuffer*.hpp"):
            shutil.copyfile(f, headers / f.name)
        meta["headers"][tag] = {f.name: digest(f) for f in headers.iterdir()}
        trace = headers / "bench" / "varlen" / "trace_stable.py"
        trace.parent.mkdir(parents=True)
        shutil.copyfile(HERE / trace.name, trace)
        counted = build / ("counted_" + tag)
        run(sys.executable, trace, counted)
        for mode in MODES:
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            name = f"trace_{tag}_{mode}"
            run("cl", *common, *flags, "/I" + str(counted), "/Fo:" + name + ".obj",
                "/Fe:" + name + ".exe", HERE / "stable.cpp")
            counts = rows(build / (name + ".exe"), "stable", 0)
            assert counts[0] == ["exceptions", str(int(mode == "on"))]
            assert len(counts) == 19 and all(r[6:8] == ["0", "0"] and r[10] == "0" for r in counts[1:])
            assert meta["traces"].setdefault(tag, counts[1:]) == counts[1:]
            for suite in ("stable", "skew"):
                stem = f"{suite}_{tag}_{mode}"
                obj = stem + ".obj"
                run("cl", "/c", *common, *flags, "/I" + str(headers), "/Fo:" + obj, HERE / (suite + ".cpp"))
                positions = set()
                for pad in PADS:
                    exe = f"{stem}_{pad}.exe"
                    extra = ["/INCLUDE:pad", f"pad{pad}.obj"] if pad else []
                    run("link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra, obj)
                    text = (build / (exe + ".map")).read_text(errors="replace")
                    addr = int(re.search(r"^ 0001:\w+\s+main\s+([0-9a-fA-F]{16}) f", text, re.M)[1], 16) % 64
                    positions.add(addr)
                    meta["images"][exe] = [digest(build / exe), addr]
                    result = rows(build / exe, suite, 0)
                    if suite == "stable":
                        assert result[0] == counts[0]
                        assert [r[12:] for r in result[1:]] == [r[12:] for r in counts[1:]]
                    else:
                        assert len(result) == 12 and meta["traces"].setdefault("skew_" + tag, result) == result
                assert len(positions) == 4
    (build / "manifest.json").write_text(json.dumps(meta, indent=2))


def measure(build, out, cpu, n):
    pin(cpu)
    out.mkdir()
    meta = json.loads((build / "manifest.json").read_text())
    assert len(meta["images"]) == 32 and n >= 8 and n % 8 == 0
    for exe, (sha, _) in meta["images"].items():
        assert digest(build / exe) == sha
    records, samples = [], {}
    for i in range(n):
        pad = PADS[(i // 2 + (i % 2) * 2) % 4]
        for mode in (MODES if i % 4 < 2 else MODES[::-1]):
            for suite in ("stable", "skew"):
                for tag in (TAGS if i % 2 == 0 else TAGS[::-1]):
                    exe = build / f"{suite}_{tag}_{mode}_{pad}.exe"
                    r = rows(exe, suite, 101 if suite == "stable" else 151)
                    records.append([i, pad, mode, suite, tag, r])
                    if suite == "stable":
                        assert r[0] == ["exceptions", str(int(mode == "on"))]
                        assert next(q for q in r if q[0] == "pool")[1:3] == ["807", "1"]
                        entries = [(q[1], "p50 p95", q[2:4]) for q in r if q[0] == "time"]
                        assert len(entries) == 13 and {e[0] for e in entries} == {
                            'create', 'destroy', 'lifetime', 'small', 'records', 'cross', 'tail', 'interleave',
                            'reserved', 'proxy_read', 'batch_read', 'proxy_write', 'batch_write'}
                        assert all(q[6] == ('808' if q[1] in ('create', 'destroy') else '101')
                                   for q in r if q[0] == 'time')
                    else:
                        assert len(r) == 4 and all(q[0] == "time" and q[3] == "151" and int(q[7]) > 0 for q in r)
                        entries = [(("skew" if q[1] == "1" else "even") + ("_cold" if q[2] == "1" else "_warm"),
                                    "p50 p95 p99 grow_p50 grow_p95 grow_p99", q[4:7] + q[8:11]) for q in r]
                    for case, stats, values in entries:
                        for key, y in zip(stats.split(), values, strict=True):
                            samples.setdefault((mode, case, key), {}).setdefault(tag, []).append(float(y))
        print("stable round", i + 1, flush=True)
    (out / "raw.json").write_text(json.dumps(dict(cpu=cpu, manifest=meta, records=records)))
    with (out / "timings.csv").open("w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("exceptions case stat g9_ns next_ns paired_pct wins pairs pad0 pad1 pad16 pad32".split())
        for key, table in samples.items():
            a, b = [table[tag] for tag in TAGS]
            assert len(a) == len(b) == n and min(a + b) > 0
            pct = [100 * (y / x - 1) for x, y in zip(a, b)]
            by_pad = [round(statistics.median(v for j, v in enumerate(pct)
                                            if (j // 2 + (j % 2) * 2) % 4 == p), 3) for p in range(4)]
            w.writerow([*key, statistics.median(a), statistics.median(b), round(statistics.median(pct), 3),
                        sum(u < 0 for u in pct), n, *by_pad])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--prepare", type=Path, nargs=2, metavar=("G9", "REVISION"))
    parser.add_argument("--out", type=Path)
    parser.add_argument("--cpu", type=int, default=6)
    parser.add_argument("--rounds", type=int, default=16)
    args = parser.parse_args()
    if bool(args.prepare) == bool(args.out) or not __debug__:
        parser.error("use either --prepare or --out, with Python assertions enabled")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    else:
        measure(args.build.resolve(), args.out, args.cpu, args.rounds)
