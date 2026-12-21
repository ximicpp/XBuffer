"""Re-link each mass benchmark at four code offsets. Windows x64, Python 3.10+."""
import argparse
import csv
import json
from pathlib import Path
import random
import re
import subprocess

from mass import HERE, MODES, digest, pin
from review_stable import PADS


def prepare(build, roots):
    build.mkdir()
    for pad in PADS[1:]:
        path = build / f"pad{pad}.cpp"
        path.write_text('#include <intrin.h>\nextern "C" void pad() {\n' +
                        '__nop();\n' * (pad - 1) + '}\n')
        subprocess.run(["cl", "/nologo", "/c", "/MT", "/GS-", "/O2", "/Gy-", path], cwd=build, check=True)
    manifest = {}
    for tag, root in zip(("ref", "t"), roots, strict=True):
        for mode in MODES:
            name = tag + "_" + mode
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            obj = name + ".obj"
            subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor",
                            "/permissive-", "/bigobj", "/O2", "/MT", "/DNDEBUG", "/DDENSITY_STABLE",
                            *flags, "/I" + str(root.resolve()), "/Fo:" + obj, HERE / "mass.cpp"],
                           cwd=build, check=True)
            starts = set()
            for pad in PADS:
                stem = name + "_" + str(pad)
                extra = ["/INCLUDE:pad", f"pad{pad}.obj"] if pad else []
                exe = stem + ".exe"
                subprocess.run(["link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + stem + ".map", *extra, obj],
                               cwd=build, check=True)
                symbols = (build / (stem + ".map")).read_text(errors="replace")
                start = int(re.search(r"^ 0001:\w+\s+main\s+([0-9a-fA-F]{16}) f", symbols, re.M)[1], 16) % 64
                starts.add(start)
                manifest[exe] = [digest(build / exe), start]
            assert len(starts) == len(PADS)
    (build / "manifest.json").write_text(json.dumps(manifest, indent=2))


def measure(build, out):
    out.mkdir()
    pin(6)
    for exe, (sha, _) in json.loads((build / "manifest.json").read_text()).items():
        assert digest(build / exe) == sha
    with (out / "layout.csv").open("w", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow("turn mode pad tag cap cycle create destroy pair c99 d99 full".split())
        for turn in range(4):
            order = [(mode, pad) for mode in MODES for pad in PADS]
            random.Random(505 + turn).shuffle(order)
            for mode, pad in order:
                tags = ("ref", "t") if (turn + (mode == "on")) % 2 else ("t", "ref")
                for cap in (0, 960):
                    for tag in tags:
                        exe = build / f"{tag}_{mode}_{pad}.exe"
                        output = subprocess.check_output([exe, "65536", str(cap), "4", "0"], text=True)
                        rows = list(csv.reader(output.splitlines()))
                        assert rows[0][0] == "start" and int(rows[0][-1]) == (mode == "off")
                        work = {r[1]: r[3] for r in rows if r[0] == "work"}
                        times = [r for r in rows if r[0] == "time"]
                        assert len(times) == len(work) == 4
                        for _, cycle, a, b, c, d, used in times:
                            assert int(used) == 65536 * 72
                            writer.writerow([turn, mode, pad, tag, cap, cycle,
                                             a, b, round(float(a) + float(b), 4), c, d, work[cycle]])
            f.flush()
            print(turn, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=2, type=Path, metavar=("BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    else:
        measure(args.build.resolve(), args.measure)
