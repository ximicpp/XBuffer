"""Generate a disposable MSVC timing diagnostic from the G8 headers and G7 workload.
Never include the generated headers in any other program.
"""
from pathlib import Path
import sys

headers, workload, out = map(Path, sys.argv[1:])
out.mkdir()
for f in headers.glob("xbuffer*.hpp"):
    (out / f.name).write_bytes(f.read_bytes())


def edit(file, before, after):
    path = out / ("xbuffer_" + file + ".hpp")
    s = path.read_text(encoding="utf8")
    assert s.count(before) == 1, before
    path.write_bytes(s.replace(before, after).encode())


# Replace the two pure size calculations with one sequential load per
# invocation. Learn answers on a warmed, complete 128-write run only.
for name, symbol, params, args, bit in [
    ("target", "append_target", "std::size_t total, std::size_t preferred", "total, preferred", 1),
    ("budget", "growth_bytes", "std::size_t requested", "requested", 2)
]:
    file = out / "xbuffer_containers.hpp"
    text = file.read_text(encoding="utf8")
    start = text.index("        inline std::size_t " + symbol + "(const XBufferCore& owner, const XString& s,",
                       text.index("        // Both the proxy and the container plan"))
    stop = text.index("\n        }", start) + len("\n        }")
    old = text[start:stop]
    wrapper = f"""
        inline std::size_t {symbol}(const XBufferCore& owner, const XString& s, {params}) noexcept {{
            if (::probe::flags & {bit}) return ::probe::{name}.next();
            const auto result = compute_{symbol}(owner, s, {args});
            if (::probe::capture) ::probe::{name}.push(result);
            return result;
        }}"""
    edit("containers", old, old.replace(symbol, "compute_" + symbol, 1) + wrapper)

# Omit only searches previously observed to miss. Successful extensions
# and coalesces still mutate the real directory in every run.
edit("arena", "if (!extra) return true;", """if (!extra) return true;
            if ((::probe::flags & 4) && !::probe::expand.next()) return false;""")
edit("arena", "            return found;\n        }\n\n    public:\n        bool try_expand_block",
     """            if (::probe::capture) ::probe::expand.push(found);
            return found;
        }

    public:
        bool try_expand_block""")
edit("arena", "            stable_heads(dir, [&](auto* e) {\n                const auto at = e[1], len = e[0];",
     """            const auto initial = bytes;
            if (!(::probe::flags & 8) || ::probe::merge.next())
            stable_heads(dir, [&](auto* e) {
                const auto at = e[1], len = e[0];""")
edit("arena", "            inband_push_zeroed(offset, bytes, 4u);\n        }\n\n        XBUFFER_DETAIL_NOINLINE void retire_block_general",
     """            if (::probe::capture) ::probe::merge.push(initial != bytes);
            inband_push_zeroed(offset, bytes, 4u);
        }

        XBUFFER_DETAIL_NOINLINE void retire_block_general""")

src = workload.read_text(encoding="utf8")
src = src[:src.index("int main(")]
src = src.replace('#include "xbuffer.hpp"', r'''namespace probe {
    unsigned flags;
    bool capture, verify;
    std::string gold;
    struct Series {
        std::size_t values[128]{};
        unsigned count{}, cursor{}, hits{};
        void push(std::size_t v) {
            if (count == 128) std::abort();
            values[count++] = v;
            hits += v != 0;
        }
        std::size_t next() {
            if (cursor >= count) std::abort();
            return values[cursor++];
        }
    } target, budget, expand, merge;
}
#include "xbuffer.hpp"''')
src = src.replace("auto b=make(); auto r=safe(b); decltype(r.a()) fields[]", """
        probe::target.cursor = probe::budget.cursor = probe::expand.cursor = probe::merge.cursor = 0;
        auto b=make(); auto r=safe(b); decltype(r.a()) fields[]""")
src = src.replace("if constexpr(compact) CHECK(core(b).relayout());", """
        if (probe::verify) {
            auto& raw = core(b).raw();
            const std::string image(raw.data(), raw.arena()->used_end);
            if (probe::capture) probe::gold = image;
            CHECK(image == probe::gold);
            unsigned bit = 1;
            for (auto* p : {&probe::target,&probe::budget,&probe::expand,&probe::merge}) {
                if (bit & probe::flags) CHECK(p->cursor == p->count);
                bit *= 2;
            }
        }
        if constexpr(compact) CHECK(core(b).relayout());""")
src += r'''
int main(int argc, char** argv) {
    CHECK(argc == 3);
    duration = std::atoi(argv[1]);
    sink = pressure_case<false>(6);
    using namespace probe;
    capture = verify = true;
    sink = pressure_case<false>(1);
    capture = false;
    flags = std::atoi(argv[2]);
    CHECK(flags <= 15);
    sink = pressure_case<false>(4);
    verify = false;
    std::printf("probe %zu %u %u %u %u %u %u\n", gold.size(), target.count, budget.count,
                expand.count, expand.hits, merge.count, merge.hits);
    measure("pressure", 4, pressure_case<false>);
}
'''
(out / "diagnostic.cpp").write_bytes(src.encode())
