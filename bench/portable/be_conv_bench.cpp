// Cost of the big-endian boundary conversion (contrib/portable) against the
// core receive and send it brackets. Scratch measurement, not part of the repo.
//
//   be_conv_bench --list
//   be_conv_bench SHAPE SIZE OP N
//
// SHAPE: blob u32 rec48 strings map player view shard
// SIZE:  small (~1 KiB), medium (~64 KiB), large (~1 MiB) wire; player is one
//        size (~10 KiB) whatever SIZE says
// OP:
//   recv_admit  XReceiver<server_peer>::reload into a kept buffer (trusted link:
//               framing check + copy), on the host-order image
//   recv_full   XReceiver<from_client>::reload (every check), host-order image
//   save_dense  save_verified_into(out, dense)
//   to_host     detail::reverse_image<T>(buf, little): what to_host runs on a
//               big-endian host (on a little-endian host the same walk)
//   to_wire     detail::reverse_image<T>(buf, big): what to_wire runs
//   copy        memcpy of the wire (reference)
//
// Only the N measured calls are counted (after one warm-up):
//   x86:   valgrind --tool=callgrind --collect-atstart=no (BE_BENCH_CALLGRIND=1)
//   other: the qemu plugin toggle_insn.so, which toggles counting each time
//          bench_mark() runs (its address is the plugin's mark= argument).
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"
#include "contrib/portable/xbuffer_portable.hpp"
#include "slg/model_xbuffer.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#if BE_BENCH_TIME
#define BENCH_TOGGLE() do {} while (0)
#elif BE_BENCH_CALLGRIND
#include <valgrind/callgrind.h>
#define BENCH_TOGGLE() CALLGRIND_TOGGLE_COLLECT
#else
extern "C" [[gnu::noinline]] void bench_mark() { asm volatile("" ::: "memory"); }
#define BENCH_TOGGLE() bench_mark()
#endif
#define COLLECT(expr) do { BENCH_TOGGLE(); expr; BENCH_TOGGLE(); } while (0)

namespace bb {
using namespace xbuffer;
struct alignas(8) Blob { XVector<std::uint8_t> v; };
struct alignas(8) Words { XVector<std::uint32_t> v; };
// 48 bytes, 11 multi-byte values of widths 2, 4 and 8, two single bytes.
struct alignas(8) Rec {
    std::int64_t id{};
    std::int32_t x{}, y{}, z{};
    std::uint16_t kind{};
    std::uint8_t flags{}, lvl{};
    float f[4]{};
    double score{};
};
struct alignas(8) Recs { XVector<Rec> v; };
struct alignas(8) Strings { XVector<XString> v; };
struct alignas(8) Map { XMap<std::int32_t, std::int64_t> m; };
} // namespace bb
XBUFFER_RECORD(bb::Blob, v)
XBUFFER_RECORD(bb::Words, v)
XBUFFER_RECORD(bb::Rec, id, x, y, z, kind, flags, lvl, f, score)
XBUFFER_RECORD(bb::Recs, v)
XBUFFER_RECORD(bb::Strings, v)
XBUFFER_RECORD(bb::Map, m)
XBUFFER_REGISTER_SCHEMA_NAME(bb::Blob, "bench.be.blob")
XBUFFER_REGISTER_SCHEMA_NAME(bb::Words, "bench.be.words")
XBUFFER_REGISTER_SCHEMA_NAME(bb::Recs, "bench.be.recs")
XBUFFER_REGISTER_SCHEMA_NAME(bb::Strings, "bench.be.strings")
XBUFFER_REGISTER_SCHEMA_NAME(bb::Map, "bench.be.map")

namespace {
using namespace xbuffer;
namespace portable = xbuffer::portable;

[[noreturn]] void die(const char* what) {
    std::fprintf(stderr, "be_conv_bench: %s\n", what);
    std::exit(1);
}
XUntypedBuffer::MaximumCapacity cap() { return XUntypedBuffer::maximum_capacity(std::size_t(64) << 20); }
std::uint32_t next(std::uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
}
// Target payload bytes per size.
std::size_t target_bytes(std::string_view size) {
    if (size == "small") return 1024;
    if (size == "medium") return 64 * 1024;
    if (size == "large") return 1024 * 1024;
    die("unknown size");
}
std::string text(std::uint32_t& s, std::size_t n) {
    std::string out(n, ' ');
    for (auto& c : out) c = static_cast<char>('a' + next(s) % 26);
    return out;
}

void fill(bb::Blob& r, std::size_t bytes, std::uint32_t& s) {
    const std::size_t n = bytes - 64;
    r.v.reserve(n);
    for (std::size_t i = 0; i < n; ++i) r.v.push_back(static_cast<std::uint8_t>(next(s)));
}
void fill(bb::Words& r, std::size_t bytes, std::uint32_t& s) {
    const std::size_t n = (bytes - 64) / 4;
    r.v.reserve(n);
    for (std::size_t i = 0; i < n; ++i) r.v.push_back(next(s));
}
void fill(bb::Recs& r, std::size_t bytes, std::uint32_t& s) {
    const std::size_t n = (bytes - 64) / sizeof(bb::Rec);
    r.v.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        bb::Rec e;
        e.id = std::int64_t(next(s)) << 20;
        e.x = std::int32_t(next(s));
        e.y = std::int32_t(next(s));
        e.z = std::int32_t(next(s));
        e.kind = static_cast<std::uint16_t>(next(s));
        e.flags = static_cast<std::uint8_t>(next(s));
        e.lvl = static_cast<std::uint8_t>(next(s));
        for (float& f : e.f) f = float(next(s) % 1000) / 7.0f;
        e.score = double(next(s)) / 3.0;
        r.v.push_back(e);
    }
}
// Half inline (<= 10 chars), half on the heap (24..40 chars): about 32 bytes
// of image per string on average (12-byte head + heap block).
void fill(bb::Strings& r, std::size_t bytes, std::uint32_t& s) {
    const std::size_t n = (bytes - 64) / 32;
    r.v.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
        r.v.emplace_back(text(s, i % 2 ? 4 + next(s) % 6 : 24 + next(s) % 17));
}
void fill(bb::Map& r, std::size_t bytes, std::uint32_t& s) {
    const std::size_t n = (bytes - 64) / 16;
    r.m.reserve(n);
    for (std::size_t i = 0; i < n; ++i) r.m.emplace(std::int32_t(i * 3 + next(s) % 3), std::int64_t(next(s)));
}

template <class Hero>
void fill_hero(Hero& h, std::uint32_t& s, int id) {
    h.id = id;
    h.level = std::int32_t(next(s) % 60 + 1);
    h.star = std::int32_t(next(s) % 6);
    h.name.assign("hero-" + std::to_string(id) + "-" + std::to_string(next(s) % 1000));
    const std::size_t skills = 2 + next(s) % 3, buffs = next(s) % 3;
    for (std::size_t i = 0; i < skills; ++i) {
        h.skills.emplace_back();
        h.skills.back().id = std::int32_t(next(s) % 500);
        h.skills.back().level = std::int32_t(next(s) % 10);
    }
    for (std::size_t i = 0; i < buffs; ++i) {
        h.buffs.emplace_back();
        h.buffs.back().id = std::int32_t(next(s) % 200);
        h.buffs.back().stacks = std::int32_t(next(s) % 5);
        h.buffs.back().expire_ms = std::int64_t(next(s)) * 1000;
    }
}
// family_ir's PlayerState: 4 armies of 9 heroes, 40 heroes, a city, research
// and items (about 10 KB, the SLG S-scale size).
void fill(slg::xm::PlayerState& p, std::size_t, std::uint32_t& s) {
    p.player_id = 900001;
    p.name.assign("player-with-a-plausible-name");
    p.city.city_id = 77;
    p.city.level = 12;
    for (int i = 0; i < 12; ++i) p.city.buildings.emplace(i * 3, std::int32_t(next(s) % 20));
    for (int i = 0; i < 6; ++i) p.city.resources.emplace(i, std::int64_t(next(s)) * 10);
    int id = 1;
    for (int a = 0; a < 4; ++a) {
        p.armies.emplace_back();
        auto& army = p.armies.back();
        army.army_id = 5000 + a;
        army.owner_id = p.player_id;
        army.x = std::int32_t(next(s) % 1000);
        army.y = std::int32_t(next(s) % 1000);
        for (int h = 0; h < 9; ++h) {
            army.heroes.emplace_back();
            fill_hero(army.heroes.back(), s, id++);
        }
        for (int t = 0; t < 4; ++t) {
            army.troops.emplace_back();
            army.troops.back().type = t;
            army.troops.back().count = std::int32_t(next(s) % 5000);
        }
    }
    for (int h = 0; h < 40; ++h) {
        p.heroes.emplace_back();
        fill_hero(p.heroes.back(), s, id++);
    }
    for (int i = 0; i < 30; ++i) p.research.emplace(i * 7, std::int32_t(next(s) % 15));
    for (int i = 0; i < 20; ++i) p.items.emplace(1000 + i * 11, std::int64_t(next(s) % 99));
}
// A map view: units with 40 fields, three strings and three small vectors
// each (about 400 bytes per unit), some marches and tiles.
void fill(slg::xm::ViewSnapshot& v, std::size_t bytes, std::uint32_t& s) {
    v.request_id = 1;
    v.tick = 99;
    v.x1 = 64;
    v.y1 = 64;
    const std::size_t units = bytes / 512 + 1;
    v.units.reserve(units);
    for (std::size_t i = 0; i < units; ++i) {
        v.units.emplace_back();
        auto& u = v.units.back();
        u.id = std::int32_t(i);
        u.kind = std::int32_t(next(s) % 5);
        u.owner = std::int32_t(next(s));
        u.x = std::int32_t(next(s) % 64);
        u.y = std::int32_t(next(s) % 64);
        u.hp = u.max_hp = std::int32_t(next(s) % 10000);
        u.level = std::int32_t(next(s) % 30);
        u.power = std::int64_t(next(s)) * 17;
        u.last_update = std::int64_t(next(s)) * 1000;
        u.in_battle = next(s) % 2;
        u.name.assign("unit-" + std::to_string(i));
        u.alliance_tag.assign(text(s, 3));
        u.owner_name.assign("owner-of-unit-" + std::to_string(i));
        u.commander.id = std::int32_t(next(s) % 300);
        for (int h = 0; h < 3; ++h) {
            u.heroes.emplace_back();
            u.heroes.back().id = std::int32_t(next(s) % 300);
            u.heroes.back().level = std::int32_t(next(s) % 60);
        }
        for (int t = 0; t < 2; ++t) {
            u.troops.emplace_back();
            u.troops.back().type = t;
            u.troops.back().count = std::int32_t(next(s) % 5000);
        }
        if (i % 3 == 0) {
            u.buffs.emplace_back();
            u.buffs.back().id = std::int32_t(next(s) % 200);
            u.buffs.back().expire_ms = std::int64_t(next(s)) * 1000;
        }
    }
    for (std::size_t i = 0; i < units / 8 + 1; ++i) {
        v.marches.emplace_back();
        v.marches.back().id = std::int32_t(i);
        v.marches.back().t1 = std::int64_t(next(s));
    }
    for (std::size_t i = 0; i < units / 4 + 1; ++i) {
        v.tiles.emplace_back();
        v.tiles.back().x = std::int32_t(next(s) % 64);
        v.tiles.back().owner = std::int64_t(next(s));
    }
}
// A shard: mostly 24-byte tiles, some cities (maps) and marches.
void fill(slg::xm::ShardState& sh, std::size_t bytes, std::uint32_t& s) {
    sh.shard_id = 3;
    sh.tick = 1000;
    sh.width = 512;
    const std::size_t tiles = bytes * 3 / 4 / sizeof(slg::xm::Tile) + 1;
    sh.tiles.reserve(tiles);
    for (std::size_t i = 0; i < tiles; ++i) {
        sh.tiles.emplace_back();
        auto& t = sh.tiles.back();
        t.x = std::int32_t(i % 512);
        t.y = std::int32_t(i / 512);
        t.terrain = std::int32_t(next(s) % 8);
        t.level = std::int32_t(next(s) % 10);
        t.owner = std::int64_t(next(s));
    }
    const std::size_t cities = bytes / 4 / 256 + 1;
    for (std::size_t i = 0; i < cities; ++i) {
        sh.cities.emplace_back();
        auto& c = sh.cities.back();
        c.city_id = std::int64_t(i);
        for (int b = 0; b < 6; ++b) c.buildings.emplace(b, std::int32_t(next(s) % 20));
        for (int r = 0; r < 4; ++r) c.resources.emplace(r, std::int64_t(next(s)));
    }
    for (std::size_t i = 0; i < cities / 2 + 1; ++i) {
        sh.marches.emplace_back();
        sh.marches.back().march_id = std::int64_t(i);
        for (int t = 0; t < 3; ++t) {
            sh.marches.back().troops.emplace_back();
            sh.marches.back().troops.back().count = std::int32_t(next(s));
        }
    }
}

std::span<std::byte> span_of(std::string& s) { return {reinterpret_cast<std::byte*>(s.data()), s.size()}; }

template <class T>
int run(std::string_view size, std::string_view op, int n) {
    std::uint32_t seed = 20261209;
    auto built = XBuffer<T>::create(std::max<std::size_t>(std::size_t(64) << 10, 4 * target_bytes(size)), cap());
    fill(built.plain_root(), target_bytes(size), seed);
    // A tight image, as a receiver holds after a load: save_compact, reload.
    std::string compact;
    built.save_compact_into(compact, XCompactOptions{0});
    auto buf = XBuffer<T>::load(std::string_view(compact), cap());
    std::string host;   // the image in host order: what the core saves here
    buf.save_verified_into(host, XSaveOptions{XWireEmission::dense});
    std::string wire = host;   // the little-endian wire
    if constexpr (!portable::host_is_wire_order)
        if (!portable::to_wire<T>(wire)) die("to_wire");
    std::fprintf(stderr, "used %zu bytes\n", host.size());

    std::size_t sink = 0;
    XUntypedBuffer dst(host.size() + 4096, cap());
    XReceiver<XLink::server_peer> rx_admit(cap());
    XReceiver<XLink::from_client> rx_full(cap());
    std::string out(wire.size(), '\0');
    std::string b = wire;
    auto reverse = [&](std::endian from) {
        if (!portable::detail::reverse_image<T>(span_of(b), from)) die("reverse_image");
    };
    // Each op: the measured call, and what must run between two of them
    // (the other direction for the reversals).
    auto measure = [&](auto&& call, auto&& between) {
        call();
        between();
#if BE_BENCH_TIME
        // Whole-loop timing, best of 9 rounds: ns per call.
        double best = 1e300;
        for (int round = 0; round < 9; ++round) {
            double spent = 0;
            for (int i = 0; i < n; ++i) {
                const auto t0 = std::chrono::steady_clock::now();
                call();
                const auto t1 = std::chrono::steady_clock::now();
                spent += std::chrono::duration<double, std::nano>(t1 - t0).count();
                between();
            }
            best = std::min(best, spent / n);
        }
        std::fprintf(stderr, "ns %.1f\n", best);
#else
        for (int i = 0; i < n; ++i) {
            COLLECT(call());
            between();
        }
#endif
    };
    auto nothing = [] {};
    if (op == "recv_admit") {
        measure([&] { sink += bool(rx_admit.reload<T>(dst, host)); }, nothing);
    } else if (op == "recv_full") {
        measure([&] { sink += bool(rx_full.reload<T>(dst, host)); }, nothing);
    } else if (op == "save_dense") {
        measure([&] { buf.save_verified_into(out, XSaveOptions{XWireEmission::dense}); sink += out.size() == host.size(); },
                nothing);
        if (out != host) die("save is not the host image");
    } else if (op == "to_host") {   // b: little -> big, counted; back, not counted
        measure([&] { reverse(std::endian::little); ++sink; }, [&] { reverse(std::endian::big); });
        if (b != wire) die("round trip changed the wire");
    } else if (op == "to_wire") {
        reverse(std::endian::little);
        measure([&] { reverse(std::endian::big); ++sink; }, [&] { reverse(std::endian::little); });
    } else if (op == "copy") {
        measure([&] {
            std::memcpy(out.data(), wire.data(), wire.size());
            asm volatile("" : : "r"(out.data()) : "memory");
            ++sink;
        }, nothing);
    } else {
        die("unknown op");
    }
    if (sink == 0) die("nothing ran");
    std::printf("%zu\n", host.size());
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--list") {
        std::puts("blob u32 rec48 strings map player view shard");
        return 0;
    }
    if (argc != 5) die("usage: be_conv_bench SHAPE SIZE OP N");
    const std::string_view shape = argv[1], size = argv[2], op = argv[3];
    const int n = std::atoi(argv[4]);
    if (shape == "blob") return run<bb::Blob>(size, op, n);
    if (shape == "u32") return run<bb::Words>(size, op, n);
    if (shape == "rec48") return run<bb::Recs>(size, op, n);
    if (shape == "strings") return run<bb::Strings>(size, op, n);
    if (shape == "map") return run<bb::Map>(size, op, n);
    if (shape == "player") return run<slg::xm::PlayerState>(size, op, n);
    if (shape == "view") return run<slg::xm::ViewSnapshot>(size, op, n);
    if (shape == "shard") return run<slg::xm::ShardState>(size, op, n);
    die("unknown shape");
}
