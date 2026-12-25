// reset() of a buffer whose last receive failed.
//
// A failed reload (or a rejected key delta) leaves the buffer empty: the
// 40-byte image header, its storage kept. reset() then needs room for the
// root. It took what the logical length had, so a buffer that does not grow by
// itself (XGrowPolicy::Explicit, the default) threw XBadAlloc ("arena
// allocation failed"; without exceptions: the fatal handler). Now the storage
// makes room first, as a proxy's write does, so for every kind of storage
//   - reset() after a failed receive gives an empty root, and the buffer is
//     filled, sent and reloaded as one that was never empty;
//   - a buffer cut to a small content resets to a larger root type.
// The same with and without exceptions (this file builds as both): reset() has
// no try_ form, so before the fix the second build stopped the program.
// Built with XBUFFER_FORCE_FULL_CHECK=0 so that admit is the real admit path.
#define XBUFFER_FORCE_FULL_CHECK 0
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"
#include "contrib/delta/xbuffer_delta.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

namespace xo = xbuffer;

namespace rfr {
struct Unit {
    std::uint64_t id{};
    xo::XString name;
    xo::XVector<std::uint32_t> values;
};
struct Small {
    std::uint32_t x{};
};
struct Wide {
    std::array<std::uint64_t, 200> cells{};
    xo::XString note;
};
} // namespace rfr
XBUFFER_RECORD(rfr::Unit, id, name, values)
XBUFFER_REGISTER_SCHEMA_NAME(rfr::Unit, "test.reset_after_failed_reload.Unit")
XBUFFER_RECORD(rfr::Small, x)
XBUFFER_REGISTER_SCHEMA_NAME(rfr::Small, "test.reset_after_failed_reload.Small")
XBUFFER_RECORD(rfr::Wide, cells, note)
XBUFFER_REGISTER_SCHEMA_NAME(rfr::Wide, "test.reset_after_failed_reload.Wide")

namespace {
using rfr::Small;
using rfr::Unit;
using rfr::Wide;
using Buffer = xo::XBuffer<Unit>;

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_reset_after_failed_reload FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

struct Store {
    const char* name;
    xo::MaximumCapacity cap;
};
std::array<Store, 7> stores() {
    using xo::XGrowPolicy;
    using xo::XStorage;
    return {{
        {"default maximum", xo::maximum_capacity(xo::XUntypedBuffer::DEFAULT_MAXIMUM_CAPACITY)},
        {"slot", xo::maximum_capacity(16320)},
        {"1 MiB", xo::maximum_capacity(1u << 20)},
        {"1 MiB pinned", xo::maximum_capacity(1u << 20).with_storage(XStorage::Pinned)},
        {"1 MiB movable", xo::maximum_capacity(1u << 20).with_storage(XStorage::Movable)},
        {"automatic", xo::maximum_capacity(1u << 20).with_growth(XGrowPolicy::Automatic)},
        {"relocating", xo::relocating(1u << 20)},
    }};
}

template <typename B>
void fill(B& b, std::uint64_t id, std::size_t count) {
    auto u = b.root();
    u.id() = id;
    u.name() = "unit " + std::to_string(id) + std::string(40, 'n');
    for (std::size_t i = 0; i < count; ++i) u.values().push_back(static_cast<std::uint32_t>(id * 100 + i));
}

// The buffer after its failed receive: reset, filled, sent, reloaded.
void works_again(const std::string& what, Buffer& dst, const xo::MaximumCapacity& cap) {
    need(!dst.has_root(), what + ": a root after a failed receive");
    auto empty = dst.reset();
    need(empty && empty.id() == 0u && empty.name().empty() && empty.values().empty() && dst.has_root(),
         what + ": reset() did not give an empty root");
    need(dst.ok(), what + ": reset() recorded a failure");
    fill(dst, 11, 300);
    need(dst.ok(), what + ": filling the reset buffer");

    auto like = Buffer::create(4096, cap);
    fill(like, 11, 300);
    const std::string sent = dst.save_verified();
    need(sent == like.save_verified(), what + ": the reset buffer sends another wire than a new one");

    // Again and again on the fast path, and as the target of a good reload.
    fill(like, 12, 5);
    need(dst.reset().id() == 0u && dst.reset().values().empty(), what + ": a second reset()");
    xo::XReceiver<xo::XLink::server_peer> rx(cap);
    need(bool(rx.reload(dst, sent)) && dst.save_verified() == sent, what + ": a reload after the reset");
}

void after_a_failed_reload(const Store& store) {
    auto src = Buffer::create(4096, store.cap);
    fill(src, 7, 100);
    const std::string good = src.save_verified();
    auto other = xo::XBuffer<Small>::create(256);
    const std::string wrong_type = other.save_verified();
    std::string bad_header = good, bad_content = good;
    bad_header[0] = static_cast<char>(bad_header[0] ^ 0x40);
    bad_content[good.size() / 2] = static_cast<char>(bad_content[good.size() / 2] ^ 0x7f);
    const struct { const char* name; std::string wire; } broken[] = {
        {"nothing", ""}, {"cut in the header", good.substr(0, 24)}, {"cut in the content", good.substr(0, good.size() - 8)},
        {"another type", wrong_type}, {"broken header", bad_header}, {"broken string", bad_content},
    };
    for (const auto& b : broken) {
        const std::string what = std::string(store.name) + ", " + b.name;
        xo::XReceiver<xo::XLink::server_peer> rx(store.cap);
        auto dst = Buffer::create(4096, store.cap);
        fill(dst, 3, 50);
        const bool full = bool(rx.reload<xo::XCheck::full>(dst, b.wire));
        if (full) {  // the flipped byte was in a value every string may hold
            need(std::strcmp(b.name, "broken string") == 0, what + ": accepted");
            continue;
        }
        works_again(what + ", full", dst, store.cap);
        if (!rx.reload(dst, b.wire)) works_again(what + ", admit", dst, store.cap);
    }
}

void after_a_rejected_key_delta(const Store& store) {
    auto src = Buffer::create(4096, store.cap);
    fill(src, 7, 100);
    xo::XDeltaBaseline base;
    std::string key = xo::save_delta(src, base);
    key.resize(key.size() - 8);
    xo::XReceiver<xo::XLink::from_server> rx(store.cap);
    auto dst = Buffer::create(4096, store.cap);
    fill(dst, 3, 50);
    xo::XDeltaCursor cursor;
    need(!xo::apply_delta(rx, dst, key, cursor), std::string(store.name) + ": a cut key delta was accepted");
    if (!dst.has_root()) works_again(std::string(store.name) + ", key delta", dst, store.cap);
}

// The low-level buffer changes its root type: the logical length was cut to
// the small content, the new root is larger than it.
void to_a_larger_root(const Store& store) {
    auto b = xo::XUntypedBuffer::create<Small>(256, store.cap);
    b.shrink_to_fit();
    need(b.get_size() < sizeof(Wide), std::string(store.name) + ": the small content");
    auto& wide = b.reset<Wide>();
    for (const auto cell : wide.cells) need(cell == 0, std::string(store.name) + ": the wide root is not empty");
    wide.cells[199] = 5;
    need(b.has_root<Wide>() && !b.has_root<Small>(), std::string(store.name) + ": the root type");
    const std::string wire = b.save_verified<Wide>();
    auto back = xo::XUntypedBuffer::try_load_verified<Wide>(wire);
    need(bool(back) && back->root<Wide>().cells[199] == 5, std::string(store.name) + ": the wide root as a wire");
}
} // namespace

int main() {
    for (const auto& store : stores()) {
        after_a_failed_reload(store);
        after_a_rejected_key_delta(store);
        to_a_larger_root(store);
    }
    std::puts("test_reset_after_failed_reload passed");
    return 0;
}
