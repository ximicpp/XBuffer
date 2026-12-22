// A send that must recompute the free blocks makes room for their directory.
//
// A retired block is recorded in the free directory, a block of the payload.
// The first directory goes into a retired block of at least 40 bytes, else
// past the used bytes; when the storage has no room there (a buffer whose
// proxies grew it to exactly what they needed, a slot its content fills) a
// small free cannot be recorded and the free state is incomplete. The next
// send recomputes it from the live graph, and the recomputation places the
// directory in a hole of at least 24 bytes or past the used bytes. With
// only smaller holes and no room it failed ("no room for the free
// directory") and the buffer could not be sent at all. Now the storage gets
// room first, as a proxy's growth would (in place, or a move of a movable
// slot), so:
//   - a buffer made with create(bytes) and filled by proxies, then one small
//     element erased, is sent, its free state is complete again, and the
//     next small free is recorded;
//   - the same for a clone of trimmed content (its slot fits the content),
//     on default and on fitted storage: the image, a delta from a baseline,
//     and both received alike;
//   - at the maximum no room can be made: every image send writes the compact
//     wire, which has no free blocks, and changes nothing. A delta patches the
//     image, so it fails (capacity_exceeded) until relayout() makes room or a
//     free of 24 bytes or more holds the directory.
// The same paths with and without exceptions (this file builds as both).
// Built with XBUFFER_FORCE_FULL_CHECK=0 so that admit is the real admit path.
#define XBUFFER_FORCE_FULL_CHECK 0
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace xo = xbuffer;

namespace fdr {
struct Root {
    xo::XVector<xo::XVector<std::uint64_t>> rows;
    xo::XString pad;
};
} // namespace fdr
XBUFFER_RECORD(fdr::Root, rows, pad)
XBUFFER_REGISTER_SCHEMA_NAME(fdr::Root, "test.free_directory_room.Root")

namespace {
using fdr::Root;
using Buffer = xo::XBuffer<Root>;

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_free_directory_room FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

std::uint32_t used_of(Buffer& b) { return b.raw().arena()->used_end; }
std::string image_of(Buffer& b) { return std::string(b.raw().data(), used_of(b)); }
bool complete(Buffer& b) { return b.raw().free_table_complete(); }

// `rows` rows of one element each (row i holds i), no block retired yet.
bool fill(Buffer& b, int rows) {
    auto r = b.root();
    if (!r.rows().reserve(static_cast<std::uint32_t>(rows))) return false;
    for (int i = 0; i < rows; ++i) {
        if (!r.rows().emplace_back()) return false;
        if (!r.rows()[i].reserve(1) || !r.rows()[i].push_back(static_cast<std::uint64_t>(i))) return false;
    }
    return true;
}
// Rows [first, first + count) hold first, first + 1, ...
bool rows_are(Buffer& b, std::uint64_t first, int count) {
    auto rows = b.root().rows();
    if (rows.size() != static_cast<std::uint32_t>(count)) return false;
    for (int i = 0; i < count; ++i)
        if (rows[i].size() != 1u || rows[i][0] != first + static_cast<std::uint64_t>(i)) return false;
    return true;
}
// The wire through a full-check receiver holds the same rows.
void received_alike(const std::string& wire, std::uint64_t first, int count, const std::string& what) {
    xo::XReceiver<xo::XLink::from_client> rx(xo::maximum_capacity(std::size_t(1) << 20));
    auto loaded = rx.load<Root, xo::XCheck::full>(wire);
    need(bool(loaded), what + ": full-check load refused");
    need(rows_are(*loaded, first, count), what + ": received rows differ");
}

void filled_by_proxies() {
    int lost = 0;
    for (int rows = 2; rows < 120; ++rows) {
        const std::string what = "create(256), " + std::to_string(rows) + " rows";
        auto b = Buffer::create(256);
        need(b.growth_policy() == xo::XGrowPolicy::InPlace, what + ": policy");
        need(fill(b, rows) && b.ok() && complete(b), what + ": fill");
        need(b.root().rows().erase(0), what + ": erase");
        if (complete(b)) continue;  // the slot had room for the directory
        ++lost;
        auto wire = b.try_save_verified();
        need(bool(wire), what + ": send after a lost free refused: " + (wire ? "" : wire.error().message));
        need(complete(b), what + ": free state still incomplete after the send");
        need(rows_are(b, 1, rows - 1), what + ": content changed by the send");
        received_alike(*wire, 1, rows - 1, what);
        // The directory now has room: the next small free is recorded.
        need(b.root().rows().erase(0) && complete(b), what + ": next small free lost");
        auto again = b.try_save_verified();
        need(bool(again), what + ": second send");
        received_alike(*again, 2, rows - 2, what + ", second send");
    }
    need(lost > 0, "no fill lost its free state: the case is not exercised");
    std::printf("  filled by proxies ok (%d of 118 fills lost the free state)\n", lost);
}

// A clone of trimmed content (a clone keeps the source's length, so the
// slot fits the content) with under 72 bytes past the used bytes.
bool tight_clone(Buffer& out, bool fitted_storage) {
    for (std::size_t pad = 0; pad < 4096; pad += 8) {
        auto s = fitted_storage ? Buffer::create(64 * 1024, xo::fitted()) : Buffer::create(64 * 1024);
        if (!fill(s, 40)) return false;
        if (pad && !s.root().pad().assign(std::string(pad, 'p'))) return false;
        s.shrink_to_fit();
        auto c = s.try_clone();
        if (!c) return false;
        if (c->raw().reservation_limit() - used_of(*c) < 72 && complete(*c)) {
            out = std::move(*c);
            return true;
        }
    }
    return false;
}

void trimmed_clone(bool fitted_storage) {
    Buffer b;
    need(tight_clone(b, fitted_storage), "no clone with a full slot found");
    need((b.growth_policy() == xo::XGrowPolicy::Fitted) == fitted_storage, "clone policy");
    const std::string pad(b.root().pad().size(), 'p');
    // A receiver follows by deltas from here.
    xo::XReceiver<xo::XLink::from_server> rx(xo::maximum_capacity(std::size_t(1) << 20));
    Buffer held = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
    xo::XDeltaBaseline base;
    xo::XDeltaCursor cursor;
    std::string d;
    need(bool(b.try_save_delta_into(d, base)), "first delta");
    need(bool(rx.apply_delta(held, d, cursor)) && image_of(held) == image_of(b), "first delta applied");

    need(b.root().rows().erase(0) && !complete(b), "a small free in a full slot is not recorded");
    auto stats = b.try_save_delta_into(d, base);
    need(bool(stats), std::string("delta after a lost free refused: ") + (stats ? "" : stats.error().message));
    need(complete(b) && rows_are(b, 1, 39) && b.root().pad().copy() == pad, "delta send: state or content");
    need(bool(rx.apply_delta(held, d, cursor)), "delta after a lost free not applied");
    need(image_of(held) == image_of(b), "receiver differs after the delta");
    auto wire = b.try_save_verified();
    need(bool(wire), "image after the delta");
    received_alike(*wire, 1, 39, "trimmed clone");
    std::printf("  trimmed clone ok (%s)\n", fitted_storage ? "fitted" : "default");
}

void at_the_maximum() {
    // Row 0 holds six elements (a 48-byte block), every other row one; rows
    // until the maximum refuses one more: no room past the used bytes.
    constexpr std::size_t maximum = 4096;
    auto b = Buffer::create(256, xo::maximum_capacity(maximum));
    auto r = b.root();
    need(r.rows().reserve(200) && r.rows().emplace_back() && r.rows()[0].reserve(6), "first row");
    for (std::uint64_t v = 0; v < 6; ++v) need(r.rows()[0].push_back(v), "first row element");
    std::uint32_t rows = 1;
    while (rows < 200 && r.rows().emplace_back() && r.rows()[rows].reserve(1) && r.rows()[rows].push_back(rows))
        ++rows;
    need(!b.ok() && rows > 3, "the maximum was not reached");
    b.clear_error();
    // The row the failure left half made goes (its block may be the only
    // free one), then a full one.
    while (r.rows().size() > rows) r.rows().pop_back();
    need(r.rows().erase(1), "erase at the maximum");
    const auto rest_alike = [&](Buffer& x) {
        auto xr = x.root().rows();
        if (xr.size() != rows - 1u || xr[0].size() != 6u) return false;
        for (std::uint32_t i = 1; i < rows - 1u; ++i)
            if (xr[i].size() != 1u || xr[i][0] != i + 1u) return false;
        return true;
    };
    if (complete(b)) {
        std::printf("  at the maximum: the free was recorded (nothing to check)\n");
        return;
    }
    need(used_of(b) + 72 > b.maximum_capacity(), "not at the maximum");
    const std::string before = image_of(b);
    const auto sent = [&](const std::string& wire, const std::string& what) {
        need(!wire.empty() && wire.size() < used_of(b), what + ": not the compact wire");
        need(image_of(b) == before && !complete(b) && b.ok(), what + ": the send changed the buffer");
        for (const auto cap : {maximum, std::size_t(1) << 20}) {
            xo::XReceiver<xo::XLink::from_client> rx(xo::maximum_capacity(cap));
            auto loaded = rx.load<Root, xo::XCheck::full>(wire);
            need(bool(loaded) && rest_alike(*loaded), what + ": received rows differ");
        }
    };
    std::string reused(maximum * 2, 'x');
    for (const auto emission : {xo::XWireEmission::automatic, xo::XWireEmission::dense, xo::XWireEmission::free_runs}) {
        const xo::XSaveOptions options{.emission = emission};
        const std::string what = "at the maximum, emission " + std::to_string(int(emission));
        auto wire = b.try_save_verified(options);
        need(bool(wire), what + ": try_save_verified refused: " + (wire ? "" : wire.error().message));
        sent(*wire, what);
        sent(b.save_verified(options), what + ", save_verified");
        need(bool(b.try_save_verified_into(reused, options)), what + ": into refused");
        sent(reused, what + ", into");
    }
    auto compact = b.try_save_compact({.slack_div = 0});
    need(bool(compact), "at the maximum: try_save_compact refused");
    sent(*compact, "at the maximum, compact");
    need(bool(b.try_save_compact()) && image_of(b) == before, "at the maximum: compact with slack");
    {
        // A copy keeps the lost block; its deltas start after a relayout.
        auto c = b.try_clone();
        need(bool(c) && rest_alike(*c), "clone at the maximum");
        xo::XDeltaBaseline base;
        std::string d;
        if (!complete(*c)) {
            const auto refused = c->try_save_delta_into(d, base);
            need(!refused && refused.error().code == xo::XErrc::capacity_exceeded, "a delta without room");
        }
        need(bool(c->relayout()) && complete(*c) && bool(c->try_save_delta_into(d, base)), "a delta after relayout()");
        xo::XReceiver<xo::XLink::from_server> rx(xo::maximum_capacity(maximum));
        Buffer held = Buffer::create(256, xo::maximum_capacity(maximum));
        xo::XDeltaCursor cursor;
        need(bool(rx.apply_delta(held, d, cursor)) && rest_alike(held), "the delta after relayout() applied");
    }
    // Row 0's block (48 bytes) holds the directory once freed.
    need(r.rows().erase(0), "free a larger block");
    auto ok = b.try_save_verified();
    need(bool(ok) && complete(b), "send once a hole holds the directory");
    xo::XReceiver<xo::XLink::from_client> rx(xo::maximum_capacity(std::size_t(1) << 20));
    auto loaded = rx.load<Root, xo::XCheck::full>(*ok);
    need(bool(loaded) && image_of(*loaded).size() > 0 && loaded->root().rows().size() == rows - 2u,
         "at the maximum: received rows differ");
    std::printf("  at the maximum ok\n");
}
} // namespace

int main() {
    filled_by_proxies();
    trimmed_clone(false);
    trimmed_clone(true);
    at_the_maximum();
    std::printf("test_free_directory_room: OK\n");
    return 0;
}
