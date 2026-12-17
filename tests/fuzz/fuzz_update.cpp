// libFuzzer harness for update(f) (experimental): rounds of changes to one
// buffer, each a script of operations read from the input and run inside
// update's f. A round's mode makes f keep its changes, return false, throw
// (with exceptions), or use the buffer itself (edit, a proxy's write, a nested
// update of it). Whatever the bytes:
//   - a round that does not commit leaves the buffer's bytes as they were,
//     with no recorded failure and no open scope; capacity_exceeded names
//     more bytes than the maximum;
//   - a committed round leaves the content the same script gives through
//     edit() on a reference buffer that never runs out, and the same bytes
//     until a commit had to relayout (the maximum was reached);
//   - two receivers, of a touches baseline and of a copy baseline with
//     touched_only, hold the buffer's bytes after every round.
//
// Input: byte 0 picks the storage (default, Automatic, relocating, pinned
// slot, virtual memory, fitted), the maximum (16 KiB, 64 KiB, 1 MiB) and whether the
// buffer keeps a touch log; then rounds of a mode byte, an operation count
// and the operations, each read from the bytes that are left (0 past the end).
//
// Built as fuzz_update (libFuzzer) and as fuzz_update_replay
// (replay_main.cpp, any compiler; regressions/update/).
#include "../support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../../xbuffer.hpp"
#include "../../xbuffer_receiver.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace fz_up {
struct Item {
    std::int32_t id{};
    std::int32_t count{};
    xbuffer::XString note;
};
struct Hit {
    std::int32_t amount{};
    std::int32_t source{};
};
struct Heal {
    std::int64_t amount{};
};
struct Player {
    std::int64_t gold{};
    xbuffer::XString name;
    xbuffer::XVector<Item> items;
    xbuffer::XMap<std::uint32_t, Item> bag;
    xbuffer::XSet<std::int32_t> tags;
    xbuffer::XOptional<xbuffer::XString> title;
    xbuffer::XVariant<Hit, Heal> last;
};
} // namespace fz_up
XBUFFER_RECORD(fz_up::Item, id, count, note)
XBUFFER_RECORD(fz_up::Hit, amount, source)
XBUFFER_RECORD(fz_up::Heal, amount)
XBUFFER_RECORD(fz_up::Player, gold, name, items, bag, tags, title, last)
XBUFFER_REGISTER_SCHEMA_NAME(fz_up::Player, "fuzz.update.Player")

namespace {
namespace xo = xbuffer;
using fz_up::Player;
using Buffer = xo::XBuffer<Player>;

[[noreturn]] void fail(const char* what) {
    std::cerr << "fuzz_update: " << what << "\n";
    std::abort();
}

struct Bytes {
    const std::uint8_t* p;
    std::size_t n;
    std::uint8_t u8() noexcept {
        if (n == 0) return 0;
        --n;
        return *p++;
    }
    std::uint32_t u16() noexcept { return u8() | (std::uint32_t(u8()) << 8); }
    // The next `count` bytes as their own reader (fewer past the end).
    Bytes take(std::size_t count) noexcept {
        const std::size_t k = count < n ? count : n;
        Bytes part{p, k};
        p += k;
        n -= k;
        return part;
    }
};

struct Thrown {};

// One round's script: the same operations whoever runs it. `stop_at` >= 0
// throws before that operation (with exceptions).
void script(Player& p, Bytes in, std::size_t ops, std::size_t maximum, int stop_at) {
    for (std::size_t k = 0; k < ops; ++k) {
#if !XBUFFER_NO_EXCEPTIONS
        if (static_cast<int>(k) == stop_at) throw Thrown{};
#else
        (void)stop_at;
#endif
        const std::uint8_t op = in.u8();
        const std::uint8_t a = in.u8();
        // A length: short mostly, now and then up to the maximum and past it.
        const auto length = [&]() -> std::size_t {
            const std::uint8_t b = in.u8();
            if (b < 240) return b;
            return maximum / 4 * (b - 239) / 4;  // a quarter of the maximum to above four
        };
        switch (op % 14) {
        case 0: p.gold += static_cast<std::int8_t>(a); break;
        case 1: p.name = std::string(length(), static_cast<char>('a' + a % 26)); break;
        case 2: {
            if (p.items.size() >= 400) break;
            auto& it = p.items.emplace_back();
            it.id = a;
            it.count = 1;
            it.note = std::string(length() % 120, 'n');
        } break;
        case 3:
            if (!p.items.empty()) p.items.erase(p.items.begin() + static_cast<std::ptrdiff_t>(a % p.items.size()));
            break;
        case 4:
            if (!p.items.empty()) p.items[a % p.items.size()].count += 1;
            break;
        case 5:
            if (!p.items.empty()) p.items[a % p.items.size()].note = std::string(length(), 'm');
            break;
        case 6: {
            auto& v = p.bag[a % 64u];
            v.id = a;
            v.note = std::string(length(), 'b');
        } break;
        case 7: (void)p.bag.erase(a % 64u); break;
        case 8: p.tags.insert(a); break;
        case 9: (void)p.tags.erase(a); break;
        case 10:
            if (a & 1) p.title = std::string(length() % 200, 't');
            else p.title.reset();
            break;
        case 11:
            if (a & 1) p.last.emplace<fz_up::Hit>(static_cast<std::int32_t>(a), 1);
            else p.last.emplace<fz_up::Heal>(static_cast<std::int64_t>(a));
            break;
        case 12:
            if (a % 8 == 0) p.items.clear();
            break;
        default:
            p.name.append(std::string(a % 64, 'x'));
            break;
        }
    }
}

// The content as text: equal for equal content, whatever the layout.
std::string dump(Buffer& b) {
    return b.read([](const Player& p) {
        std::string out = std::to_string(p.gold) + "|" + std::string(std::string_view(p.name)) + "|";
        for (const auto& it : p.items)
            out += std::to_string(it.id) + "," + std::to_string(it.count) + "," + std::string(std::string_view(it.note)) + ";";
        out += "|";
        for (const auto& [key, it] : p.bag)
            out += std::to_string(key) + ":" + std::to_string(it.id) + "," + std::string(std::string_view(it.note)) + ";";
        out += "|";
        for (const std::int32_t t : p.tags) out += std::to_string(t) + ",";
        out += "|";
        if (p.title.has_value()) out += "T" + std::string(std::string_view(*p.title));
        out += "|" + std::to_string(p.last.index());
        if (const auto* h = p.last.get_if<fz_up::Hit>()) out += "h" + std::to_string(h->amount);
        if (const auto* h = p.last.get_if<fz_up::Heal>()) out += "e" + std::to_string(h->amount);
        return out;
    });
}
std::string image(Buffer& b) { return std::string(b.raw().data(), b.raw().arena()->used_end); }

Buffer make(int storage, std::size_t maximum) {
    switch (storage) {
    case 0: return Buffer::create(4096, xo::maximum_capacity(maximum));
    case 1: return Buffer::create(4096, xo::maximum_capacity(maximum).with_growth(xo::XGrowPolicy::Automatic));
    case 2: return Buffer::create(4096, xo::relocating(maximum));
    case 3: return Buffer::create(4096, xo::maximum_capacity(maximum).with_storage(xo::XStorage::Pinned));
    case 5: return Buffer::create(256, xo::fitted(maximum));
    default:
        return Buffer::create(4096, xo::maximum_capacity(maximum < (std::size_t(512) << 10) ? std::size_t(512) << 10 : maximum)
                                        .with_storage(xo::XStorage::Pinned));
    }
}

void run(Bytes in) {
    const std::uint8_t first = in.u8();
    static const std::size_t maxima[3] = {std::size_t(16) << 10, std::size_t(64) << 10, std::size_t(1) << 20};
    const int storage = first % 6;
    const bool tracked = (first & 0x80) != 0;
    const std::size_t big = std::size_t(64) << 20;
    Buffer home = make(storage, maxima[(first / 6) % 3]);
    Buffer ref = Buffer::create(4096, xo::maximum_capacity(big).with_growth(xo::XGrowPolicy::Automatic));
    const std::size_t maximum = home.raw().maximum_capacity();
    xo::XDeltaBaseline touches_base(xo::XDeltaRecord::touches), copy_base;
    xo::XDeltaOptions touched;
    touched.touched_only = true;
    Buffer held1 = Buffer::create(4096, xo::maximum_capacity(big));
    Buffer held2 = Buffer::create(4096, xo::maximum_capacity(big));
    xo::XDeltaCursor c1, c2;
    xo::XReceiver<xo::XLink::from_server> rx(xo::maximum_capacity(big));
    std::string d;
    const auto follow = [&] {
        if (!tracked) return;
        home.save_delta_into(d, touches_base);
        if (!d.empty() && !rx.apply_delta(held1, d, c1)) fail("a touches delta was rejected");
        home.save_delta_into(d, copy_base, touched);
        if (!d.empty() && !rx.apply_delta(held2, d, c2)) fail("a copy delta was rejected");
        if (image(held1) != image(home) || image(held2) != image(home)) fail("a receiver differs");
    };
    follow();
    auto proxy = home.root();
    bool same_bytes = true;
    for (int round = 0; round < 32 && in.n != 0; ++round) {
        const std::uint8_t mode = in.u8();
        const std::size_t ops = 1 + in.u8() % 12;
        const Bytes ops_in = in.take(ops * 3);
        const std::string before = image(home);
        int stop_at = -1;
        const int kind = mode % 8;  // 0 abort, 1 throw, 2 edit in f, 3 proxy write in f, 4 nested, else keep
#if !XBUFFER_NO_EXCEPTIONS
        if (kind == 1) stop_at = static_cast<int>(mode / 8 % ops);
#endif
        xo::XUpdateResult r(xo::XErrc::unspecified);
        bool threw = false;
#if !XBUFFER_NO_EXCEPTIONS
        try {
#endif
            r = home.update([&](Player& p) {
                script(p, ops_in, ops, maximum, stop_at);
                if (kind == 2 && home.edit([](Player& q) { q.gold = 1; })) fail("edit entered a lent buffer");
                if (kind == 3) proxy.gold() = 5;
                if (kind == 4 && home.update([](Player& q) { q.gold = 2; }).code() != xo::XErrc::borrowed)
                    fail("a nested update of the same buffer was not refused");
                return kind != 0;
            });
#if !XBUFFER_NO_EXCEPTIONS
        } catch (const Thrown&) {
            threw = true;
        }
#endif
        if (home.raw().pinned()) fail("left pinned");
        if (!home.ok()) fail("a failure was left recorded");
        if (threw || !r) {
            if (image(home) != before) fail("a round that did not commit changed the buffer");
            if (!threw) {
                const xo::XErrc code = r.code();
                const bool expected = code == xo::XErrc::aborted ||
                                      code == xo::XErrc::capacity_exceeded ||
                                      (code == xo::XErrc::borrowed && (kind == 2 || kind == 3)) ||
                                      (code == xo::XErrc::unspecified && kind == 1);
                if (!expected) fail("an unexpected code");
                if (code == xo::XErrc::capacity_exceeded && r.needed_bytes() <= maximum)
                    fail("capacity_exceeded names no more than the maximum");
                if (kind == 0 && code != xo::XErrc::aborted && code != xo::XErrc::capacity_exceeded)
                    fail("f returned false but the code is not aborted");
            }
            follow();
            continue;
        }
        if (kind == 0 || kind == 2 || kind == 3) fail("a round that must not commit committed");
        if (!ref.edit([&](Player& p) { script(p, ops_in, ops, maximum, -1); })) fail("the reference edit failed");
        if (dump(home) != dump(ref)) fail("the committed content differs from the reference");
        if (same_bytes) {
            if (home.raw().arena()->used_end < ref.raw().arena()->used_end) {
                same_bytes = false;  // the commit relayouted at the maximum
            } else if (image(home) != image(ref)) {
                fail("the committed bytes differ from the reference before any relayout");
            }
        }
        follow();
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    run(Bytes{data, size});
    return 0;
}

// Seeds: random inputs of every storage, maximum and tracking choice.
extern "C" int XBufferFuzzWriteSeeds(const char* dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::mt19937_64 rng(0x0bda7e);
    for (int k = 0; k < 60; ++k) {
        std::string input(64 + rng() % 1500, '\0');
        for (char& c : input) c = static_cast<char>(rng());
        input[0] = static_cast<char>(k % 18 + (k & 1) * 0x80);
        std::ofstream(fs::path(dir) / ("seed-" + std::to_string(k)), std::ios::binary) << input;
    }
    return 0;
}
