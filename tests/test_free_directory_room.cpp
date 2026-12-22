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
//   - the same for a clone of trimmed content (its slot fits the content):
//     the image, a delta from a baseline, and both received alike;
//   - a free lost between two deltas, from either kind of baseline;
//   - at the maximum no room can be made: every image send writes the compact
//     wire, which has no free blocks, and changes nothing. A delta patches the
//     image, so it fails (capacity_exceeded) until relayout() makes room or a
//     free of 24 bytes or more holds the directory;
//   - inside a read() or edit() scope the storage gets no room for it, as plain
//     references point there: the send takes the image from a copy that has,
//     and the buffer stays where it is, in one piece or split.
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
bool tight_clone(Buffer& out) {
    for (std::size_t pad = 0; pad < 4096; pad += 8) {
        auto s = Buffer::create(64 * 1024);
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

void trimmed_clone() {
    Buffer b;
    need(tight_clone(b), "no clone with a full slot found");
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
    std::printf("  trimmed clone ok\n");
}

// Every send there is, in one read() or edit() scope: what arrives, and what
// is left of the buffer.
struct Sender {
    Buffer& b;
    std::uint64_t first;
    int count;
    std::string pad;
    xo::XReceiver<xo::XLink::from_client> rx{xo::maximum_capacity(std::size_t(1) << 20)};
    // Who follows by deltas, one per kind of baseline.
    struct Follower {
        xo::XDeltaBaseline base;
        Buffer held = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
        xo::XDeltaCursor cursor;
    };
    Follower compares{xo::XDeltaBaseline(xo::XDeltaRecord::copy)};
    Follower by_touches{xo::XDeltaBaseline(xo::XDeltaRecord::touches)};

    void arrived(Buffer& x, const std::string& what) const {
        need(rows_are(x, first, count) && x.root().pad().copy() == pad, what + ": the content received");
    }
    void delta(const std::string& what) {
        delta_to(by_touches, what + ", touches");
        delta_to(compares, what);
    }
    void delta_to(Follower& follower, const std::string& what) {
        auto& [base, held, cursor] = follower;
        std::string d;
        auto sent = b.try_save_delta_into(d, base);
        need(bool(sent), what + ": delta: " + (sent ? "" : sent.error().message));
        // (Empty: nothing changed since the last one.)
        need(d.empty() || bool(rx.apply_delta(held, d, cursor)), what + ": delta not applied");
        arrived(held, what + ", delta");
        // A receiver of the image has the same bytes.
        auto wire = b.try_save_verified(xo::XSaveOptions{xo::XWireEmission::dense});
        need(bool(wire) && *wire == image_of(held), what + ": the image and the deltas differ");
    }
    void all(const std::string& what, bool in_scope = true) {
        const bool split = b.raw().split();
        const char* const at = b.raw().data();
        xo::XReceiver<xo::XLink::from_client> full(xo::maximum_capacity(std::size_t(1) << 20));
        const auto receive = [&](const auto& wire, const std::string& how) {
            need(bool(wire), what + ", " + how + ": " + (wire ? "" : wire.error().message));
            auto loaded = full.load<Root, xo::XCheck::full>(*wire);
            need(bool(loaded), what + ", " + how + ": full-check load refused");
            arrived(*loaded, what + ", " + how);
        };
        receive(b.try_save_verified(), "automatic");
        receive(b.try_save_verified(xo::XSaveOptions{xo::XWireEmission::dense}), "dense");
        receive(b.try_save_verified(xo::XSaveOptions{xo::XWireEmission::free_runs}), "free_runs");
        receive(b.try_save_compact(), "compact");
#if !XBUFFER_NO_EXCEPTIONS
        receive(xo::XResult<std::string>(b.save_verified(xo::XSaveOptions{xo::XWireEmission::dense})), "save_verified");
#endif
        delta(what);
        need(!in_scope || (b.raw().split() == split && b.raw().data() == at), what + ": a send moved or split the buffer");
    }
};

// A free that is lost between two deltas: the next one recomputes the free
// state first. (From a touches baseline it went by the short path, which sent
// the image with the incomplete state, and the receiver's full check refused
// it.)
void between_deltas(Sender::Follower Sender::* kind) {
    int lost = 0;
    for (int n = 30; n < 4000; ++n) {
        auto b = Buffer::create(256);
        need(fill(b, 4) && b.root().pad().assign(std::string(n, 'x')), "a full slot");
        const std::string what = "deltas, a string of " + std::to_string(n);
        // (One follower: the short path is for the only baseline of a buffer.)
        Sender s{b, 0, 4, std::string(n, 'x')};
        s.delta_to(s.*kind, what);
        b.root().rows()[3][0] = 3u;
        s.delta_to(s.*kind, what + " after a write");
        need(b.root().rows().erase(0), what + ": erase");
        s.first = 1;
        s.count = 3;
        if (complete(b)) continue;
        ++lost;
        s.delta_to(s.*kind, what + " after a lost free");
        need(complete(b), what + ": the free state after the delta");
    }
    need(lost > 100, "no full slot lost its free state between deltas");
    std::printf("  between deltas ok (%d of 3970 lengths lost the free state)\n", lost);
}

#if !(defined(XBUFFER_PIN_QUARANTINE) && XBUFFER_PIN_QUARANTINE) && !(defined(XBUFFER_HARDENED) && XBUFFER_HARDENED)
#  define SENDS_IN_SCOPES 1  // (the builds with a quarantine refuse them)
void inside_a_scope() {
    // Four short rows, then the first of a slot that a string of n
    // characters fills, erased: no free block holds a directory.
    int lost = 0;
    for (int n = 30; n < 4000; ++n) {
        auto b = Buffer::create(256);
        need(fill(b, 4) && b.root().pad().assign(std::string(n, 'x')) && b.root().rows().erase(0), "a full slot");
        if (complete(b)) continue;
        ++lost;
        const std::string what = "a string of " + std::to_string(n);
        Sender s{b, 1, 3, std::string(n, 'x')};
        need(b.ok() && b.read([&](const Root& r) {
            s.all(what + " in read()");
            {   // While a borrowed wire exists (XBUFFER_USE_CHECK looks at both).
                std::string scratch;
                auto wire = b.try_borrow_wire(scratch);
                need(bool(wire), what + ": borrowed in read()");
                s.all(what + " in read(), borrowed");
            }
            return r.rows.size() == 3u && r.rows[0][0] == 1u && r.pad.size() == std::size_t(n);
        }), what + ": the plain references of the scope");
        s.delta(what + " after read()");
        need(b.edit([&](Root& r) {
            std::uint64_t& row = r.rows[0][0];
            s.all(what + " in edit()");
            row = 7;
            r.rows[2][0] = 9;
            row = 1;
            r.rows[2][0] = 3;
            b.touch(row);
            s.delta(what + " in edit() again");
        }), what + ": edit()");
        s.all(what + " after the scopes", false);
        need(complete(b), what + ": the free state after the scopes");
    }
    need(lost > 100, "no full slot lost its free state");
    // A scope that split the buffer reads a copy; every fill of its slot.
    Buffer tight;
    need(tight_clone(tight), "no clone with a full slot found");
    need(tight.root().rows().erase(0) && !complete(tight), "a small free in a full slot is not recorded");
    for (std::size_t pad = 1024; pad < 2048; pad += 8) {
        auto b = tight.clone();
        const std::string what = "a split scope with " + std::to_string(pad);
        Sender s{b, 1, 39, std::string(pad, 'q')};
        need(b.edit([&](Root& r) {
            r.pad.assign(s.pad);
            need(b.raw().split(), what + ": not split");
            s.all(what);
            r.rows[0][0] = 1;
            b.touch(r.rows[0][0]);
            s.delta(what + " again");
        }), what);
        s.all(what + ", after it", false);
    }
    std::printf("  inside a scope ok (%d of 3970 lengths lost the free state)\n", lost);
}
#endif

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
    const auto every_send = [&](const std::string& where) {
        std::string reused(maximum * 2, 'x');
        for (const auto emission : {xo::XWireEmission::automatic, xo::XWireEmission::dense, xo::XWireEmission::free_runs}) {
            const xo::XSaveOptions options{.emission = emission};
            const std::string what = where + ", emission " + std::to_string(int(emission));
            auto wire = b.try_save_verified(options);
            need(bool(wire), what + ": try_save_verified refused: " + (wire ? "" : wire.error().message));
            sent(*wire, what);
            sent(b.save_verified(options), what + ", save_verified");
            need(bool(b.try_save_verified_into(reused, options)), what + ": into refused");
            sent(reused, what + ", into");
        }
        auto compact = b.try_save_compact({.slack_div = 0});
        need(bool(compact), where + ": try_save_compact refused");
        sent(*compact, where + ", compact");
        need(bool(b.try_save_compact()) && image_of(b) == before, where + ": compact with slack");
    };
    every_send("at the maximum");
#if defined(SENDS_IN_SCOPES)
    b.read([&](const Root&) {
        every_send("in a scope at the maximum");
        xo::XDeltaBaseline base;
        std::string d;
        const auto refused = b.try_save_delta_into(d, base);
        need(!refused && refused.error().code == xo::XErrc::capacity_exceeded, "a delta in a scope at the maximum");
    });
    need(b.ok() && image_of(b) == before && !complete(b), "a scope at the maximum");
#endif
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
    trimmed_clone();
    between_deltas(&Sender::compares);
    between_deltas(&Sender::by_touches);
#if defined(SENDS_IN_SCOPES)
    inside_a_scope();
#endif
    at_the_maximum();
    std::printf("test_free_directory_room: OK\n");
    return 0;
}
