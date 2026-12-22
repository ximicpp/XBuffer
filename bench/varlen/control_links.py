"""Isolate the unshipped full-chain handoff from string changes and pad order."""
from concurrent.futures import ThreadPoolExecutor
import csv
from pathlib import Path
from statistics import median
import subprocess as sp
import sys

from review_stable import HERE, MODES, PADS, digest

N = 32768
TAGS = ("ref", "links")
KEY = "turn tag mode pad workers proxy".split()
METRICS = "create write verify destroy pair full".split()


def build(out, tag, h, m):
    name = tag + m
    flags = ["/EHsc"] if m == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
    with (out / (name + ".log")).open("xb") as f:
        def run(*args):
            sp.run(args, cwd=out, stdout=f, stderr=sp.STDOUT, check=True)
        run("cl", "/nologo", "/std:c++20", "/utf-8", "/O2", "/MT", "/DNDEBUG", "/bigobj",
            "/Zc:preprocessor", "/permissive-", "/c", "/DCONTROL_PROBE", *flags, "/I" + str(h),
            "/Fo:" + name + ".obj", HERE / "owner_workers.cpp")
        for pad in PADS:
            extra = ["/INCLUDE:pad", f"pad{pad}.obj"] if pad else []
            run("link", "/NOLOGO", f"/OUT:{name}_{pad}.exe", *extra, name + ".obj")


def plan():
    for i in range(2):
        for m in MODES:
            for p in PADS:
                for n in [1, 4]:
                    for path in (0, 2):
                        for t in TAGS if (i + PADS.index(p) + MODES.index(m)) % 2 else TAGS[::-1]:
                            yield i, t, m, p, n, path


def measure(out, headers):
    out.mkdir()
    a, b = [{f.name: digest(f) for f in root.glob("xbuffer*.hpp")} for root in headers]
    assert a.keys() == b.keys() and [k for k in a if a[k] != b[k]] == ["xbuffer_arena.hpp"]
    for pad in PADS[1:]:
        src = out / f"pad{pad}.cpp"
        src.write_text('#include <intrin.h>\nextern "C" void pad() {\n' +
                       '__nop();\n' * (pad - 1) + '}\n', encoding="utf8")
        sp.run(["cl", "/nologo", "/c", "/MT", "/GS-", "/O2", "/Gy-", src], cwd=out, check=True)
    with ThreadPoolExecutor(4) as pool:
        jobs = [pool.submit(build, out, t, h, m) for t, h in zip(TAGS, headers, strict=True) for m in MODES]
        for j in jobs:
            j.result()
    with (out / "links.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow([*KEY, "wave", *METRICS[:4]])
        for i, t, m, p, n, path in plan():
            exe = out / f"{t}{m}_{p}.exe"
            data = sp.check_output([exe, str(N), str(n), "0", "5", "0", str(path)], text=True)
            rows = list(csv.reader(data.splitlines()))
            assert len(rows) == 6 and rows[-1][0] == "trim"
            for wave, r in enumerate(rows[:-1]):
                assert list(map(int, r[:5])) == [N, n, 0, wave, int(m == "off")]
                assert int(r[9]) == (N if wave else 0)
                w.writerow([i, t, m, p, n, path, wave, *r[5:9]])
            f.flush()


def summarize(path):
    groups = {}
    with path.open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == [*KEY, "wave", *METRICS[:4]]
        for case in plan():
            samples = []
            i, t, m, p, n, mode = case
            for wave in range(5):
                line = next(rows)
                assert line[:-4] == list(map(str, (*case, wave)))
                a, b, c, d = [int(x) / N for x in line[-4:]]
                assert min(a, b, c, d) > 0
                if wave:
                    samples.append((a, b, c, d, a + d, a + b + c + d))
            groups.setdefault((n, mode), {})[t, i, m, p] = [sum(col) / 4 for col in zip(*samples)]
        assert next(rows, None) is None
    out = ["workers proxy metric ref_ns links_ns paired_pct wins pairs".split()]
    for (n, mode), g in sorted(groups.items()):
        for j, key in enumerate(METRICS):
            x, y = [[g[t, i, m, p][j] for i in range(2) for m in MODES for p in PADS] for t in TAGS]
            ratios = [100 * (b / a - 1) for a, b in zip(x, y)]
            out.append([n, mode, key, *(round(median(v), 3) for v in (x, y, ratios)),
                        sum(z < 0 for z in ratios), len(ratios)])
    return out


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 4:
        sys.exit("control_links.py NEW_OUTPUT PRIOR_HEADERS EXPERIMENTAL_HEADERS")
    out, *headers = [Path(s).resolve() for s in sys.argv[1:]]
    measure(out, headers)
    with (out / "links_summary.csv").open("x", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(summarize(out / "links.csv"))
