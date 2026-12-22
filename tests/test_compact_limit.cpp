// save_compact near the buffer's maximum: the slack of XCompactOptions is left
// out when it alone would take the wire past maximum_capacity(), so a receiver
// with the same maximum accepts every compact wire.
//   - content of growing size at 4 KiB, 64 KiB and 1 MiB, once in a few large
//     vectors and once in many of 8 elements: every wire loads at the same
//     maximum with the same values. Its bytes are those a buffer with the
//     default maximum writes, with slack while that fits and else without;
//   - slack_div = 0 and save_verified do not change;
//   - the string (empty, reused), span and offset forms write the same wire,
//     and a span that is too small learns the size of that wire;
//   - save_verified of a buffer with many freed blocks, which goes compact;
//   - a composed wire follows the same rule. One that passes the draft's
//     maximum even without slack is as before: the draft's maximum does not
//     bound what other buffers add;
//   - with and without exceptions (this file builds as both).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>

namespace xo = xbuffer;

namespace cl {
struct Unit {
    std::uint64_t id{};
    xo::XVector<std::uint64_t> values;
};
struct World {
    std::uint64_t tick{};
    xo::XString name;
    xo::XVector<std::uint64_t> large;
    xo::XVector<Unit> units;
};
} // namespace cl
XBUFFER_RECORD(cl::Unit, id, values)
XBUFFER_RECORD(cl::World, tick, name, large, units)
XBUFFER_REGISTER_SCHEMA_NAME(cl::World, "test.compact_limit.World")

namespace {
using cl::World;
using Buffer = xo::XBuffer<World>;
constexpr xo::XCompactOptions kTight{.slack_div = 0};
constexpr xo::XCompactOptions kSlack{};

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_compact_limit FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

// About `bytes` of content in blocks of exactly its size: one large vector, or
// units of 8 values each.
void fill(Buffer& b, std::size_t bytes, bool small) {
    const bool ok = b.edit([&](World& w) {
        w.tick = bytes;
        w.name = "a name past the inline size";
        const std::size_t n = bytes / (small ? sizeof(cl::Unit) + 64 : 8);
        if (small) {
            w.units.reserve(n);
            for (std::size_t i = 0; i != n; ++i) {
                auto& unit = w.units.emplace_back();
                unit.id = i;
                unit.values.reserve(8);
                for (std::uint64_t k = 0; k != 8; ++k) unit.values.push_back(i * 8 + k);
            }
        } else {
            w.large.reserve(n);
            for (std::size_t i = 0; i != n; ++i) w.large.push_back(i);
        }
    });
    need(ok && b.ok(), "fill: refused at " + std::to_string(bytes));
}

// The receiver's maximum is the sender's: it takes the wire, and the values are
// `values` (their tight wire).
void accepted(const std::string& wire, std::size_t maximum, const std::string& values, const std::string& where) {
    need(wire.size() <= maximum, where + ": " + std::to_string(wire.size()) + " bytes, past the maximum");
    auto received = Buffer::try_load(wire, xo::maximum_capacity(maximum));
    need(received.has_value(), where + ": refused by a receiver with the same maximum");
    need(received->save_compact(kTight) == values, where + ": other values");
}

// Every form of save_compact writes `want`.
void every_form(Buffer& b, const std::string& want, const std::string& where) {
    std::string out;
    b.save_compact_into(out);
    need(out == want, where + ": save_compact_into");
    out.reserve(want.size() * 2 + 64);
    b.save_compact_into(out);
    need(out == want, where + ": reused output");
    std::string exact;
    exact.reserve(want.size());
    b.save_compact_into(exact);
    need(exact == want, where + ": output with room for this wire only");
    auto tried = b.try_save_compact();
    need(tried && *tried == want, where + ": try_save_compact");

    need(b.save_compact_into(std::span<char>{}) == want.size(), where + ": size asked for");
    std::string packet(want.size() * 3 + 64, 'P');
    need(b.save_compact_into(std::span<char>(packet).first(want.size() - 1)) == want.size() &&
             packet.find_first_not_of('P') == std::string::npos, where + ": short span");
    need(b.save_compact_into(std::span<char>(packet).first(want.size())) == want.size() &&
             packet.compare(0, want.size(), want) == 0 && packet[want.size()] == 'P', where + ": exact span");
    packet.assign(packet.size(), 'P');
    need(b.save_compact_into(std::span<char>(packet)) == want.size() && packet.compare(0, want.size(), want) == 0 &&
             packet.find_first_not_of('P', want.size()) == std::string::npos, where + ": roomy span");

    for (const std::size_t room : {std::size_t(0), want.size() * 2}) {
        std::string frame = "head";
        frame.reserve(room);
        need(b.save_compact_at(frame, 4) == want.size() && frame == "head" + want, where + ": save_compact_at");
    }
}

// Content from half of the maximum to nearly all of it.
void levels(std::size_t maximum, bool small) {
    unsigned with = 0, without = 0;
    const std::size_t room = maximum - 256;
    for (std::size_t part = 16; part <= 32; ++part) {
        const std::size_t bytes = room / 32 * part;
        const std::string where = std::to_string(maximum) + (small ? " small " : " large ") + std::to_string(part) + "/32";
        auto b = Buffer::create(256, xo::maximum_capacity(maximum));
        auto free = Buffer::create(256);   // the default maximum
        fill(b, bytes, small);
        fill(free, bytes, small);
        const auto tight = free.save_compact(kTight);
        const auto slack = free.save_compact();
        need(slack.size() > tight.size(), where + ": no slack to leave out");
        need(b.save_compact(kTight) == tight, where + ": slack_div = 0 changed");
        accepted(tight, maximum, tight, where + " tight");
        const bool fits = slack.size() <= maximum;
        ++(fits ? with : without);
        const auto& want = fits ? slack : tight;
        accepted(b.save_compact(), maximum, tight, where);
        every_form(b, want, where);
        // save_verified: the image as it stands.
        const auto image = b.save_verified();
        constexpr std::size_t head = sizeof(xo::XWireHeader);
        need(image.size() == b.get_size() && (std::endian::native != std::endian::little ||
                 image.compare(head, image.npos, b.raw().data() + head, image.size() - head) == 0),
             where + ": save_verified changed");
        accepted(image, maximum, tight, where + " save_verified");
    }
    need(with > 2 && without > 2, "levels: one side of the rule only");
    std::printf("  %7zu %s: %u sizes with slack, %u without\n", maximum, small ? "small" : "large", with, without);
}

// Many freed blocks: save_verified goes compact, with slack when it fits.
void churned() {
    constexpr std::size_t maximum = 64u << 10;
    auto b = Buffer::create(256, xo::maximum_capacity(maximum));
    fill(b, maximum - 256, true);
    std::size_t refused = 0;
    for (unsigned freed = 0;; ++freed) {
        need(b.edit([&](World& w) { w.units.pop_back(); }), "churned: pop_back");
        const auto units = b.read([](const World& w) { return w.units.size(); });
        if (units < 200) break;
        const auto tight = b.save_compact(kTight);
        accepted(b.save_verified(), maximum, tight, "churned save_verified " + std::to_string(units));
        std::string out;
        b.save_verified_into(out);
        accepted(out, maximum, tight, "churned save_verified_into " + std::to_string(units));
        const auto slack = Buffer::try_load(tight)->save_compact();   // the default maximum
        refused += slack.size() > maximum;
        need(b.save_compact() == (slack.size() <= maximum ? slack : tight), "churned: save_compact");
    }
    need(refused > 100, "churned: the slack always fits");
}

// A draft of `maximum` with the large vector of another buffer.
void composed(std::size_t maximum, std::size_t bytes) {
    const std::string where = "composed " + std::to_string(maximum) + "/" + std::to_string(bytes);
    auto source = Buffer::create(256);
    fill(source, bytes, false);
    auto draft = Buffer::create(256, xo::maximum_capacity(maximum));
    auto free = Buffer::create(256);
    const auto compose = [&](Buffer& to, xo::XCompactOptions options) {
        std::string out;
        to.save_compact_into(out, options, xo::xassign(to.plain_root().large, source.plain_root().large));
        std::string again = out;
        again.reserve(out.size() * 2);
        to.save_compact_into(again, options, xo::xassign(to.plain_root().large, source.plain_root().large));
        need(again == out, where + ": reused output");
        std::string packet(out.size(), 'P');
        need(to.save_compact_into(std::span<char>(packet), options,
                                  xo::xassign(to.plain_root().large, source.plain_root().large)) == out.size() &&
                 packet == out, where + ": span");
        std::string frame = "head";
        need(to.save_compact_at(frame, 4, options, xo::xassign(to.plain_root().large, source.plain_root().large)) ==
                     out.size() && frame == "head" + out, where + ": save_compact_at");
        return out;
    };
    const auto tight = compose(free, kTight);
    const auto slack = compose(free, kSlack);
    need(compose(draft, kTight) == tight, where + ": slack_div = 0 changed");
    const bool left_out = slack.size() > maximum && tight.size() <= maximum;
    need(compose(draft, kSlack) == (left_out ? tight : slack), where + ": wrong slack");
}
} // namespace

int main() {
    for (const std::size_t maximum : {std::size_t(4) << 10, std::size_t(64) << 10, std::size_t(1) << 20})
        for (const bool small : {false, true}) levels(maximum, small);
    churned();
    for (const std::size_t bytes : {1000u, 3400u, 3700u, 3900u, 4100u, 20000u}) composed(4096, bytes);
    for (const std::size_t bytes : {30000u, 57000u, 60000u, 65000u, 70000u, 200000u}) composed(64u << 10, bytes);
    std::puts("test_compact_limit OK");
}
