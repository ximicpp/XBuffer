"""First public create before owner-map initialization, one sample per process."""
from pathlib import Path
import csv
from statistics import median
import subprocess
import sys
from mass import FLAGS, HERE, MODES, pin

g16 = sys.argv[1:2] == ["--g16"]
if g16:
    del sys.argv[1]
    FLAGS = dict(g14="BASE_SLOT", g15="CANDIDATE", g16="CANDIDATE")
if __name__ != "__main__" or not __debug__ or len(sys.argv) != 5:
    sys.exit("usage: python first.py [--g16] NEW_DIRECTORY OLD PREVIOUS CANDIDATE")
out = Path(sys.argv[1]).resolve()
out.mkdir()
roots = [Path(d).resolve() for d in sys.argv[2:]]
fixture, boundary, _ = (HERE / "mass.cpp").read_text().partition("static void measure(")
assert boundary
(out / "first.cpp").write_text(fixture + r"""
int main() {
    alignas(B) unsigned char host[sizeof(B)];
    const auto before = memory();
    auto start = Clock::now();
    B* b = ::new (host) B(make_owner(0));
    const auto made = ns(start);
    check(b->ok() && !b->plain_root().id);
    const auto open = b->accessible_bytes();
    const auto bound = b->maximum_capacity();
    const auto m = memory();
    start = Clock::now();
    std::destroy_at(b);
    const auto freed = ns(start);
    std::printf("%llu,%llu,%zu,%zu,%llu,%llu\n", made, freed, open, bound,
                m.bytes - before.bytes, m.ws - before.ws);
}
""")
for mode in MODES:
    for tag, flag in FLAGS.items():
        root = roots[list(FLAGS).index(tag)] if g16 else roots[0 if tag == "main" else 2 if tag == "g15" else 1]
        flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
        name = tag + "_" + mode
        subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                        "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/D" + flag, "/I" + str(root),
                        "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", "first.cpp"], cwd=out, check=True)
pin(6)
samples = {}
with (out / "first.csv").open("w", newline="") as f:
    w = csv.writer(f, lineterminator="\n")
    w.writerow("mode tag round position first_ns destroy_ns open maximum private_delta ws_delta".split())
    for i in range(2 * len(FLAGS)):
        for mode in (MODES if i % 2 else MODES[::-1]):
            order = list(FLAGS)
            order = order[i % len(order):] + order[:i % len(order)]
            for pos, tag in enumerate(order if i < len(order) else order[::-1]):
                exe = out / (tag + "_" + mode + ".exe")
                row = list(map(int, subprocess.check_output([exe], text=True).strip().split(",")))
                assert len(row) == 6
                if tag in ("fixed", "g15", "g16"):
                    assert row[2:4] == [4032, 4194240]
                w.writerow([mode, tag, i, pos, *row])
                samples.setdefault((mode, tag), []).append(row)
for key, rows in samples.items():
    print(*key, *[median(col) for col in zip(*rows)])
