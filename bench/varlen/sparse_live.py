"""Retain scattered live neighbours. Uses the same OS counters as density.py."""
import csv
from pathlib import Path
import subprocess
import sys

from mass import COLUMNS, HERE

if __name__ != "__main__" or len(sys.argv) != 5 or not __debug__:
    sys.exit("usage: python sparse_live.py NEW_DIRECTORY G14 G15 G16")
out = Path(sys.argv[1]).resolve()
out.mkdir()
fixture, boundary, _ = (HERE / "mass.cpp").read_text().partition("int main(")
assert boundary
(out / "sparse.cpp").write_text(fixture + r"""
int main() {
    constexpr unsigned n = 65536;
    std::vector<B> owners;
    std::vector<Q> roots;
    owners.reserve(n);
    roots.reserve(n);
    const auto base = memory();
    for (U i = 0; i < n; ++i) {
        auto& b = owners.emplace_back(make_owner(960));
        b.root().id() = i + 1;
        MEMORY_BASIC_INFORMATION m{};
        check(!!VirtualQuery(b.raw().data(), &m, sizeof m));
        roots.push_back(reinterpret_cast<Q>(m.AllocationBase));
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    unsigned prev = 1;
    for (unsigned step : {1u, 4u, 64u, 4096u, 0u}) {
        for (U i = prev - 1; i < n; i += prev) {
            if (!step || (i + 1) % step) {
                B removed = std::move(owners[i]);
            }
        }
        trim_slot_storage();
        trim_stable_cache();
        if (step) for (U i = step - 1; i < n; i += step)
            check(owners[i].root().id().get() == i + 1);
        const Q live = step ? n / step : 0;
        measure("remaining", step, base, roots, live * 72, live * 256);
        prev = step;
    }
}
""")
with (out / "scattered.csv").open("w", newline="") as f:
    writer = csv.writer(f, lineterminator="\n")
    writer.writerow(["tag", "stride", *COLUMNS["mem"].split()[1:]])
    for tag, root in zip(("g14", "g15", "g16"), sys.argv[2:], strict=True):
        flag = "/DDENSITY_SLOT" if tag == "g14" else "/DDENSITY_STABLE"
        subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                        "/bigobj", "/O2", "/MT", "/DNDEBUG", "/EHsc", flag, "/I" + str(Path(root).resolve()),
                        "/Fo:" + tag + ".obj", "/Fe:" + tag + ".exe", "sparse.cpp"], cwd=out, check=True)
        rows = subprocess.check_output([out / (tag + ".exe")], text=True)
        for kind, *values in csv.reader(rows.splitlines()):
            assert kind == "mem" and len(values) == len(COLUMNS["mem"].split())
            if tag != "g14" and not int(values[0]):
                assert not int(values[4]) and not int(values[5])
            writer.writerow([tag, *values])
