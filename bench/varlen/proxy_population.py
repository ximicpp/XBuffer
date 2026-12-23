"""Check how shifting existing code affects the second candidate's owner benchmark."""
import csv
from pathlib import Path
import random
from statistics import median
import subprocess
import sys

import compare
from nested_layout import FLAGS, positions
from nested_shape import code
from review_stable import digest, MODES

# The 176-byte ref_control change and 96-byte local COMDAT difference
# leave two address ranges with different displacements. The shim
# object precedes the entire workload. Match make_ctl and main. The
# factory retains the other 96 B displacement.
LINKS = (("prior", 0, 0), ("default", 0, 0), ("prior", 176, 0), ("default", 0, 96),
         ("prior", 432, 0), ("default", 256, 96))
TURNS, N = 8, 65536


def build(out, images, roots):
    out.mkdir()
    source = "#include <intrin.h>\n"
    for i, prefix in enumerate(("aaaStart", "maaMiddle"), 1):
        for n in sorted({link[i] for link in LINKS} - {0}):
            source += f"__declspec(noinline) void {prefix}{n}() {{\n" + "__nop();\n" * (n - 4) + "}\n"
    (out / "shim.cpp").write_text(source)
    if not roots:
        subprocess.run(["cl", "/nologo", "/c", "/MT", "/O2", "/Gy", "shim.cpp"], cwd=out, check=True)
    with (out / "positions.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("mode link tag a b object image create cache make main".split())
        for mode in MODES:
            for tag, root in zip(("prior", "default"), roots):
                stem = f"mass_{tag}_{mode}"
                (out / "probe.cpp").write_text((images / f"mass_{tag}.cpp").read_text(encoding="utf8")
                                               + "\n" + source, encoding="utf8")
                subprocess.run(["cl", "/nologo", "/c", "/std:c++20", "/utf-8", "/Zc:preprocessor",
                                "/permissive-", "/bigobj", "/O2", "/MT", "/DNDEBUG", "/DDENSITY_STABLE",
                                *(["/EHsc"] if mode == "on" else FLAGS), "/I" + str(root), "/Fo:" + stem + ".obj",
                                "probe.cpp"], cwd=out, check=True)
            for i, (tag, a, b) in enumerate(LINKS):
                obj = (out if roots else images) / f"mass_{tag}_{mode}.obj"
                exe = f"{mode}_{i}.exe"
                extra = [f"/INCLUDE:?{name}{n}@@YAXXZ" for name, n in (("aaaStart", a), ("maaMiddle", b)) if n]
                subprocess.run(["link", "/NOLOGO", "/OUT:" + exe, "/MAP:" + exe + ".map", *extra,
                                *(["shim.obj"] if extra and not roots else []), obj], cwd=out, check=True)
                if i < 2:
                    assert code(out / exe) == code(images / f"mass_{tag}_{mode}_0.exe")
                pos = positions(out / (exe + ".map"))
                starts = [next(v for k, v in pos.items() if k.startswith(prefix))
                          for prefix in ("?create@?$XBuffer@USmall", "?create_v@StableCache", "?make_ctl@", "main")]
                w.writerow([mode, i, tag, a, b, digest(obj), digest(out / exe), *starts])


def schedule():
    for turn in range(TURNS):
        for mode in MODES if turn % 2 else MODES[::-1]:
            ids = list(range(len(LINKS)))
            random.Random(21510 + turn * 2 + int(mode == "on")).shuffle(ids)
            for i in ids:
                yield turn, mode, i


def measure(out):
    compare.pin(6)
    with (out / "samples.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn mode link image wave create destroy full used".split())
        for turn, mode, i in schedule():
            exe = out / f"{mode}_{i}.exe"
            rows = list(csv.reader(subprocess.check_output([exe, str(N), "0", "3", "0"], text=True).splitlines()))
            assert rows[0][-1] == str(int(mode == "off")) and rows[-1][0] == "trim"
            for j in range(3):
                work, times = rows[1 + j * 2:3 + j * 2]
                assert work[:2] == ["work", str(j)] and times[:2] == ["time", str(j)]
                w.writerow([turn, mode, i, digest(exe), j, times[2], times[3], work[3], times[6]])


def check(out, together=False):
    with (out / "positions.csv").open() as f:
        rows = csv.DictReader(f)
        images = {}
        for mode in MODES:
            controls = {}
            for i, (tag, a, b) in enumerate(LINKS):
                row = next(rows)
                assert list(row.values())[:5] == list(map(str, [mode, i, tag, a, b]))
                start = controls.setdefault(tag, row)
                assert row["object"] == start["object"]
                for k in ("create", "cache", "make", "main"):
                    assert int(row[k]) - int(start[k]) == a + (0 if together and k in ("create", "cache") else b)
                if i in (3, 5):
                    assert all(row[k] == previous[k] for k in ("make", "main"))
                    assert all(int(row[k]) - int(previous[k]) == (0 if together else 96) for k in ("create", "cache"))
                previous = row
                images[mode, i] = row["image"]
        assert next(rows, None) is None
    pairs = {}
    with (out / "samples.csv").open() as f:
        rows = csv.reader(f)
        next(rows)
        for t, m, i in schedule():
            for wave in range(3):
                row = next(rows)
                assert row[:5] == list(map(str, [t, m, i, images[m, i], wave]))
                assert int(row[-1]) == N * 72
                create, destroy, full = map(float, row[5:8])
                assert 0 < create < create + destroy < full
                if wave == 2:
                    pairs[t, m, i] = create, create + destroy
        assert next(rows, None) is None
    for m in MODES:
        for i in range(0, len(LINKS), 2):
            delta = [median(100 * (pairs[t, m, i + 1][j] / pairs[t, m, i][j] - 1) for t in range(TURNS))
                     for j in range(2)]
            print("warm owner", m, i, "paired create / pair %", *(round(v, 3) for v in delta))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 3, 5):
        sys.exit("usage: proxy_population.py OUT [TYPED_IMAGES [G20 TRIAL]]")
    target = Path(sys.argv[1]).resolve()
    if len(sys.argv) > 2:
        build(target, Path(sys.argv[2]).resolve(), [Path(p).resolve() for p in sys.argv[3:]])
        measure(target)
    check(target, len(sys.argv) == 5 or (target / "probe.cpp").is_file())
