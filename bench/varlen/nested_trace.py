"""Untimed MSVC controls for the nested loop. Only edit copies in a fresh directory."""
import csv
from pathlib import Path
import subprocess
import sys

from nested_layout import FLAGS
from review_stable import HERE, MODES, digest

TAGS = ("g16", "g17", "g18")
CASES = (("append1", 1, 256), ("append4", 4, 256), ("append16", 16, 256), ("default16", 16, 0),
         ("room16", 16, 32768), ("default200", 200, 0), ("default8192", 8192, 0))
COUNTERS = "hot spare find grow soft chars".split()


def instrument(path, root):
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
    (path / "trace.cpp").write_bytes(src.encode())


def measure(out, roots):
    out.mkdir()
    with (out / "trace.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["tag", "mode", "case", "used", "logical", "open", "free", *COUNTERS, "image"])
        for tag, root in zip(TAGS, roots, strict=True):
            path = out / tag
            instrument(path, root)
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
                    assert len(fields) == 10 and image.stat().st_size == fields[0]
                    w.writerow([tag, mode, case, *fields, digest(image)])
                    image.rename(path / (mode + "_" + case + ".bin"))
    check(out)


def check(out):
    images, before = {}, {}
    with (out / "trace.csv").open() as f:
        rows = csv.DictReader(f)
        for tag in TAGS:
            for mode in MODES:
                for case, count, initial in CASES:
                    r = next(rows)
                    assert list(r.values())[:3] == [tag, mode, case]
                    state = [r[k] for k in ("used", "logical", "open", "free", "image")]
                    assert images.setdefault(case, state) == state, (tag, mode, case, state)
                    counters = [int(r[k]) for k in COUNTERS]
                    assert counters[:2] == [1, 0]
                    if tag != "g18":
                        assert before.setdefault((mode, case), counters) == counters
                    if count == 16:
                        assert counters[2:5] == ([1, 0, 0] if tag == "g18" else [3, 2, 2 if mode == "off" else 0])
                        assert counters[5] == int(mode == "off" and initial == 256)
        assert next(rows, None) is None
    print("Verified nested images, lookups, fallback calls and allocation checks")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) not in (2, 5):
        sys.exit("usage: nested_trace.py DATA [G16 G17 G18]")
    out = Path(sys.argv[1]).resolve()
    if len(sys.argv) == 2:
        check(out)
    else:
        measure(out, map(Path, sys.argv[2:]))
