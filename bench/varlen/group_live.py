"""Observe actual allocation bases, independent pages and sparse group retention."""
import csv
from pathlib import Path
import subprocess
import sys

from mass import COLUMNS, HERE

if __name__ != "__main__" or len(sys.argv) != 4 or not __debug__:
    sys.exit("usage: python group_live.py NEW_DIRECTORY G15 G16")
out = Path(sys.argv[1]).resolve()
out.mkdir()
fixture, boundary, _ = (HERE / "mass.cpp").read_text().partition("int main(")
assert boundary
(out / "groups.cpp").write_text(fixture + r"""
int main(int argc, char** argv) {
    check(argc == 2);
    constexpr unsigned n = 65536;
    const unsigned bound = std::atoi(argv[1]);
    std::vector<B> owners;
    std::vector<Q> roots;
    owners.reserve(n);
    roots.reserve(n);
    const auto base = memory();
    unsigned grouped = 0;
    for (U i = 0; i < n; ++i) {
        auto& b = owners.emplace_back(bound ? B::create(128, stable(bound)) : B::create());
        b.root().id() = i + 1;
        check(b.root().name().assign("alice") && b.raw().arena()->used_end == 72);
        MEMORY_BASIC_INFORMATION m{};
        check(!!VirtualQuery(b.raw().data(), &m, sizeof m));
        roots.push_back(reinterpret_cast<Q>(m.AllocationBase));
#ifdef GROUPED
        using Map = detail::OwnerMap;
        grouped += !!(Map::entry(reinterpret_cast<Q>(b.raw().data())) & Map::grouped);
#endif
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    std::printf("regions,%zu,%u\n", roots.size(), grouped);
    unsigned prev = 1;
    for (unsigned step : {1u, 16u, 64u, 4096u, 0u}) {
        for (U i = prev - 1; i < n; i += prev) {
            if (!step || (i + 1) % step) {
                B removed = std::move(owners[i]);
            }
        }
        trim_stable_cache();
        Q logical = 0;
        if (step) for (U i = step - 1; i < n; i += step) {
            check(owners[i].root().id().get() == i + 1 && owners[i].plain_root().name.view() == "alice");
            logical += owners[i].get_size();
        }
        const Q live = step ? n / step : 0;
        measure("remaining", step, base, roots, live * 72, logical);
        prev = step;
    }
}
""")
with (out / "groups.csv").open("w", newline="") as f:
    writer = csv.writer(f, lineterminator="\n")
    writer.writerow(["tag", "limit", "initial_regions", "grouped_owners", "stride", *COLUMNS["mem"].split()[1:]])
    for tag, root in zip(("g15", "g16"), sys.argv[2:], strict=True):
        flags = ["/DGROUPED"] if tag == "g16" else []
        subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                        "/bigobj", "/O2", "/MT", "/DNDEBUG", "/EHsc", *flags, "/I" + str(Path(root).resolve()),
                        "/Fo:" + tag + ".obj", "/Fe:" + tag + ".exe", "groups.cpp"], cwd=out, check=True)
        for limit in (0, 192):
            rows = subprocess.check_output([out / (tag + ".exe"), str(limit)], text=True)
            region, *samples = csv.reader(rows.splitlines())
            assert region[0] == "regions" and len(samples) == 5
            n = 65536
            expected = (n, 0) if tag == "g15" else (4, 0) if limit else (32 + (n - 32) // 16, n - 32)
            assert tuple(map(int, region[1:])) == expected, region
            for kind, *values in samples:
                assert kind == "mem" and len(values) == len(COLUMNS["mem"].split())
                step, mapped, commit = map(int, (values[0], values[4], values[5]))
                if not step:
                    assert not mapped and not commit
                elif not limit or tag == "g15":
                    assert commit == (n // step) * 4096
                    if tag == "g15" or step == 1:
                        assert mapped == (n // step) << 22
                    elif step == 16:
                        # Two independent survivors plus one in each 64 MiB group.
                        assert mapped == (2 << 22) + ((n - 32) << 22)
                    else:
                        assert mapped == (n // step) << 26
                elif step == 1:
                    assert mapped == commit == n * 256
                writer.writerow([tag, limit, *region[1:], *values])
