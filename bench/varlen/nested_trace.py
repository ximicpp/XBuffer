"""Untimed MSVC controls for the nested loop. Only edit copies in a fresh directory."""
import csv
from pathlib import Path
import subprocess
import sys

from nested_layout import FLAGS
from review_stable import HERE, MODES, digest

TAGS = ("g16", "g17", "g18")
CURRENT = ("g17", "g18", "g19")
G20 = ("g18", "g19", "g20")
G21 = ("g19", "g20", "g21")
INDEXED = (*G20, "g21")
CASES = (("append1", 1, 256), ("append4", 4, 256), ("append16", 16, 256), ("default16", 16, 0),
         ("room16", 16, 32768), ("default200", 200, 0), ("default8192", 8192, 0))
COUNTERS = "hot spare find grow soft chars".split()
ALLOC = "first slow undersized lookups futile".split()


def instrument(path, root, allocation=False):
    path.mkdir()
    for header in root.glob("xbuffer*.hpp"):
        text = header.read_text(encoding="utf8")
        edits = {
            "xbuffer_virtual_memory.hpp": [("++cache.hits;", "if (hot) ++::calls.hot; else ++::calls.spare;")],
            "xbuffer_proxy.hpp": [("Found refind(Anchor a, std::size_t off) noexcept {", "++::calls.find;"),
                                   ("bool grow_emplace() noexcept {", "++::calls.grow;")],
            "xbuffer_containers.hpp": [
                ("bool soft_preflight_slow(const Head* head, std::size_t bytes) noexcept {",
                 "if constexpr (std::is_same_v<Head, XString>) ++::calls.chars; else ++::calls.soft;")],
        }
        if allocation:
            if header.name == "xbuffer_arena.hpp":
                lookup = "std::uint32_t* const e = inband_find(reinterpret_cast<std::uint32_t*>(base + dir), bytes);"
                start = text.index("void* inband_allocate_small(")
                stop = text.index("static void inband_take_head(", start)
                assert text[start:stop].count(lookup) == 1
                text = text[:start] + text[start:stop].replace(
                    lookup, "++::calls.lookups; if (free_block_bytes() < bytes) ++::calls.futile;\n" + lookup
                ) + text[stop:]
            edits["xbuffer_proxy.hpp"].extend([
                ("void* first_block(const Anchor& a, std::uint32_t bytes) noexcept {", "++::calls.first;"),
                ("void* first_block_slow(XBufferCore& owner, std::uint32_t bytes) noexcept {",
                 "++::calls.slow;\n            if (owner.free_block_bytes() < bytes && owner.has_room(bytes))"
                 " ++::calls.undersized;")
            ])
        for pattern, extra in edits.get(header.name, []):
            assert text.count(pattern) == 1
            text = text.replace(pattern, pattern + "\n            " + extra)
        (path / header.name).write_bytes(text.encode())
    src = (HERE / "varlen.cpp").read_text(encoding="utf8").split("static Q vector_case(")[0]
    src = "struct Counts { unsigned hot, spare, find, grow, soft, chars; } calls;\n" + src
    marker = "auto a = p.root().items();"
    assert src.count(marker) == 1
    src = src.replace(marker, marker + "\n        auto* base = p.raw().data();")
    marker = "const auto& v = p.plain_root().items;"
    assert src.count(marker) == 1
    src = src.replace(marker, marker + r"""
        CHECK(base == p.raw().data() && p.ok() && int(v.size()) == count);
        if (capture) {
            for (int j = 0; j < count; ++j) CHECK(v[j].id == j && v[j].note.view() == mid);
            CHECK(p.try_save_verified());
            const auto used = p.raw().arena()->used_end;
            FILE* f = nullptr;
            CHECK(!fopen_s(&f, "image.bin", "wb"));
            CHECK(std::fwrite(base, 1, used, f) == used && std::fclose(f) == 0);
            std::printf("%u,%zu,%zu,%u,%u,%u,%u,%u,%u,%u\n", used, p.get_size(), p.raw().accessible_bytes(),
                        p.raw().arena()->free_bytes, calls.hot, calls.spare, calls.find, calls.grow,
                        calls.soft, calls.chars);
        }""")
    src = "bool capture;\n" + src + r"""
int main(int argc, char** argv) {
    CHECK(argc == 3);
    const int count = std::atoi(argv[1]), initial = std::atoi(argv[2]);
    auto gold = nested(1, count, initial);
    calls = {};
    capture = true;
    CHECK(nested(1, count, initial) == gold);
}
"""
    if allocation:
        src = src.replace("soft, chars;", "soft, chars, first, slow, undersized, lookups, futile;")
        src = src.replace(r'%u\n", used', r'%u,%u,%u,%u,%u,%u\n", used')
        src = src.replace("calls.soft, calls.chars);",
                          "calls.soft, calls.chars, calls.first, calls.slow, calls.undersized,"
                          " calls.lookups, calls.futile);")
    (path / "trace.cpp").write_bytes(src.encode())


def measure(out, roots, allocation=False, tags=None):
    out.mkdir()
    with (out / "trace.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        counters = COUNTERS + (ALLOC if allocation else [])
        w.writerow(["tag", "mode", "case", "used", "logical", "open", "free", *counters, "image"])
        for tag, root in zip(tags or (CURRENT if allocation else TAGS), roots, strict=True):
            path = out / tag
            instrument(path, root, allocation)
            for mode in MODES:
                flags = ["/EHsc"] if mode == "on" else FLAGS
                name = mode + ".exe"
                subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                                "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/Fe:" + name, "trace.cpp"],
                               cwd=path, check=True)
                for case, count, initial in CASES:
                    result = subprocess.check_output([path / name, str(count), str(initial)], cwd=path, text=True)
                    fields = list(map(int, result.strip().split(",")))
                    image = path / "image.bin"
                    assert len(fields) == 4 + len(counters) and image.stat().st_size == fields[0]
                    w.writerow([tag, mode, case, *fields, digest(image)])
                    image.rename(path / (mode + "_" + case + ".bin"))
    check(out, allocation, tags)


def check(out, allocation=False, tags=None):
    images, before = {}, {}
    slow = {}
    with (out / "trace.csv").open() as f:
        rows = csv.DictReader(f)
        for tag in tags or (CURRENT if allocation else TAGS):
            for mode in MODES:
                for case, count, initial in CASES:
                    r = next(rows)
                    assert list(r.values())[:3] == [tag, mode, case]
                    state = [r[k] for k in ("used", "logical", "open", "free", "image")]
                    assert images.setdefault(case, state) == state, (tag, mode, case, state)
                    counters = [int(r[k]) for k in COUNTERS]
                    assert counters[:2] == [1, 0]
                    key = (mode, case, tag in INDEXED)
                    assert before.setdefault(key, counters) == counters
                    if allocation:
                        first, calls, avoidable, lookups, futile = (int(r[k]) for k in ALLOC)
                        assert first == count + 1 and 0 <= avoidable <= calls <= first
                        assert 0 <= futile <= lookups
                        necessary = calls - avoidable, lookups - futile
                        assert slow.setdefault((mode, case), necessary) == necessary
                    if count == 16:
                        assert counters[2:5] == ([1, 0, 0] if tag in INDEXED
                                                 else [3, 2, 2 if mode == "off" else 0])
                        assert counters[5] == int(mode == "off" and initial == 256)
        assert next(rows, None) is None
    print("Verified nested images, lookups, fallback calls and allocation checks")


if __name__ == "__main__":
    tags = G20 if sys.argv[1:2] == ["--g20"] else None
    if sys.argv[1:2] == ["--g21"]:
        tags = G21
    allocation = tags is not None or sys.argv[1:2] == ["--g19"]
    if allocation:
        del sys.argv[1]
    if not __debug__ or len(sys.argv) not in (2, 5):
        sys.exit("usage: nested_trace.py [--g19|--g20|--g21] DATA [BASE PREVIOUS CANDIDATE]")
    out = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 2:
        check(out, allocation, tags)
    else:
        measure(out, map(Path, sys.argv[2:]), allocation, tags)
