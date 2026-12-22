"""Generate disposable G8/G9 counters. Compile trace.cpp and short.cpp in the output directory.

Usage: python trace_throughput.py HEADER_ROOT G7_WORKLOAD_CPP NEW_DIRECTORY
The timing programs must be built separately, using unmodified headers.
"""
from pathlib import Path
import sys

headers, workload, out = map(Path, sys.argv[1:])
out.mkdir()
for f in headers.glob("xbuffer*.hpp"):
    (out / f.name).write_bytes(f.read_bytes())


def after(text, needle, code):
    if text.count(needle) != 1:
        raise ValueError(f"expected one {needle!r}")
    return text.replace(needle, needle + "\n" + code)


def patch(file, needle, code):
    path = out / ("xbuffer_" + file + ".hpp")
    path.write_bytes(after(path.read_text(encoding="utf8"), needle, code).encode())


patch("proxy", "const auto bytes = fixed_detail::growth_bytes(*a.ctl->core, *now, value.size());",
      "++::events.slow; if (!bytes) ++::events.credit;")
patch("containers", "void assign_general(std::string_view rhs) {", "++::events.general;")
patch("containers", "std::size_t total, std::size_t preferred) noexcept {", "++::events.plans;")
patch("arena", "StableSpace stable_space(std::size_t end) const noexcept {", "++::events.search;")
patch("arena", "void* inband_split_as(std::uint32_t* e, std::uint32_t bytes) noexcept {", "++::events.split;")

prefix = """
struct Events {
    unsigned slow{}, credit{}, general{}, plans{}, search{}, split{};
};
static Events events;
"""
stable = Path(__file__).with_name("stable.cpp").read_text(encoding="utf8")
stable = stable[:stable.index("int main(")]
stable = after(stable, "item.id() = i;", """
            auto free = b.raw().free_block_bytes();
            auto end = b.raw().arena()->used_end;
            auto logical = b.get_size();
            auto credit = events.credit;""")
stable = after(stable, "CHECK(item.note().assign(part));", """
            if (credit != events.credit) {
                CHECK(free == b.raw().free_block_bytes() + 72 && b.raw().arena()->used_end == end);
                CHECK(logical == b.get_size() && logical - end < 72);
                if (!credit || i != previous + 1)
                    std::printf("credit_run,%u,%u,%u,%zu\\n", i, unsigned(free), end, logical);
                previous = i;
            }""")
stable = after(stable, "auto items = root.items();", "        U previous = 0;")
stable += r"""
int main() {
    mode = "local";
    configure();
    for (unsigned pass = 0; pass < 4; ++pass) {
        auto b = B::create(256, cap);
        auto base = b.raw().data();
        auto epoch = b.raw().epoch();
        events = {};
        sink = fill<true>(b, cases[2]);
        CHECK(b.ok() && b.raw().data() == base && b.raw().epoch() == epoch);
        const auto& items = b.plain_root().items;
        for (U i = 0; i < 8192; ++i)
            CHECK(items[i].id == i && items[i].note.view() == std::string_view(input).substr(0, 64));
        std::printf("cross,%u,%u,%zu,%u,%u,%u,%u,%u\n", pass, b.raw().arena()->used_end, b.get_size(),
                    events.slow, events.credit, events.general, events.search, events.split);
    }
}
"""
(out / "trace.cpp").write_bytes((prefix + stable).encode())

short = workload.read_text(encoding="utf8")
short = short[:short.index("int main(")]
short = after(short, "auto b=make(); auto r=safe(b); decltype(r.a()) fields[]{r.a(),r.b(),r.c(),r.d()};", """
        const auto& row = plain(b);
        const XString* f[]{&row.a,&row.b,&row.c,&row.d};
        auto base = b.raw().data();
        auto epoch = b.raw().epoch();
        unsigned moves=0, copied=0, grown=0;
        events = {};""")
short = after(short, "CHECK(fields[j%4].append(chunk));", """
            CHECK(b.raw().data() == base && b.raw().epoch() == epoch);
            if (len && old != s.data()) ++moves, copied += len;
            grown += cap != s.capacity();""")
short = after(short, "for(int j=0;j<128;++j) {", """
            const auto& s = *f[j%4];
            auto old = s.data();
            auto len = s.size(), cap = s.capacity();""")
short = after(short, "if constexpr(compact) CHECK(core(b).relayout());", r"""
        std::printf("pressure,%u,%u,%zu,%u,%u,%u,%u,%u,%u\n", unsigned(i), b.raw().arena()->used_end,
                    b.get_size(), moves, copied, grown, events.plans, events.search, events.split);""")
short += "int main() { sink = pressure_case<false>(8); }\n"
(out / "short.cpp").write_bytes((prefix + short).encode())
