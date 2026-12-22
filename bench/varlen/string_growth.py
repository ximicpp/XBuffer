"""Serial Windows x64 append comparison. The first directory is the control."""
from concurrent.futures import ThreadPoolExecutor
import csv
from pathlib import Path
import statistics as st
import subprocess as sp
import sys

from review_stable import MODES, PADS, pin

HERE = Path(__file__).resolve().parent
LENGTHS = (1, 4, 8, 10, 15, 16, 17, 24, 31, 32, 33, 63)


def build(out, tag, headers, mode):
    name = f"{tag}_{mode}"
    flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
    with (out / (name + ".log")).open("xb") as f:
        def run(*args):
            sp.run(args, cwd=out, stdout=f, stderr=sp.STDOUT, check=True)
        run("cl", "/nologo", "/std:c++20", "/utf-8", "/O2", "/MT", "/DNDEBUG", "/bigobj",
            "/Zc:preprocessor", "/permissive-", "/c", *flags, "/I" + str(headers),
            "/Fo:" + name + ".obj", HERE / "string_growth.cpp")
        for pad in PADS:
            extra = ["/INCLUDE:pad", f"pad{pad}.obj"] if pad else []
            run("link", "/NOLOGO", f"/OUT:{name}_{pad}.exe", *extra, name + ".obj")


def measure(out, headers):
    out.mkdir()
    for pad in PADS[1:]:
        src = out / f"pad{pad}.cpp"
        src.write_text('#include <intrin.h>\nextern "C" void pad() {\n' +
                       '__nop();\n' * (pad - 1) + '}\n', encoding="utf8")
        sp.run(["cl", "/nologo", "/c", "/MT", "/GS-", "/O2", "/Gy-", src], cwd=out, check=True)
    with ThreadPoolExecutor(6) as pool:
        jobs = [pool.submit(build, out, tag, h, m) for tag, h in headers.items() for m in MODES]
        for j in jobs:
            j.result()
    pin(6)
    tags = list(headers)
    with (out / "strings.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn pad tag mode proxy reserve length bytes steps ns".split())
        for turn in range(4):
            for m in MODES:
                for i, pad in enumerate(PADS):
                    k = (turn + i) % len(tags)
                    order = tags[k:] + tags[:k]
                    for t in order if turn % 2 == 0 else order[::-1]:
                        exe = out / f"{t}_{m}_{pad}.exe"
                        data = sp.check_output([exe, "512"], text=True)
                        lines = list(csv.reader(data.splitlines()))
                        assert len(lines) == 52
                        for off, *r in lines:
                            assert int(off) == (m == "off")
                            w.writerow([turn, pad, t, m, *r])
            f.flush()


def summarize(path, rounds=512, lengths=LENGTHS):
    data = {}
    mixed = sum(lengths[i * 7 % len(lengths)] for i in range(128))
    with path.open(newline="") as f:
        for turn, pad, tag, mode, proxy, reserve, length, size, steps, ns in list(csv.reader(f))[1:]:
            key = (mode, int(proxy), int(reserve), int(length))
            assert int(steps) == rounds * 128 and int(ns) > 0
            assert int(size) == (int(length) * 128 if int(length) else mixed)
            pairs = data.setdefault(key, {}).setdefault(tag, {})
            sample = (int(turn), int(pad))
            assert sample not in pairs
            pairs[sample] = int(ns) / int(steps)
    assert set(data) == {(m, p, r, n) for m in MODES for p in (0, 1) for r in (0, 1) for n in (*lengths, 0)}
    out = ["mode proxy reserve length tag prior_ns current_ns paired_pct wins pairs".split()]
    for key, runs in sorted(data.items()):
        assert len(runs) >= 2
        base = runs["ref"]
        assert set(base) == {(t, p) for t in range(4) for p in PADS}
        for tag, r in runs.items():
            if tag == "ref":
                continue
            assert r.keys() == base.keys()
            changes = [(r[i] / base[i] - 1) * 100 for i in r]
            out.append([*key, tag, *(round(st.median(a), 3) for a in (base.values(), r.values(), changes)),
                        sum(x < 0 for x in changes), len(changes)])
    return out


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) < 4:
        raise SystemExit("string_growth.py NEW_OUTPUT ref=OLD_HEADERS tag=NEW_HEADERS ...")
    out = Path(sys.argv[1]).resolve()
    headers = {t: Path(h).resolve() for t, h in (arg.split("=", 1) for arg in sys.argv[2:])}
    assert next(iter(headers)) == "ref"
    measure(out, headers)
    with (out / "strings_summary.csv").open("x", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(summarize(out / "strings.csv"))
