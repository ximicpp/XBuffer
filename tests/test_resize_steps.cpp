// resize() in small steps. A step past the capacity to less than 1.125 of it
// takes the block push_back would take, so n steps move the elements a
// logarithmic number of times; a larger one sizes the block exactly.
//
//   - One element at a time to 10,000, in edit() and through proxies: records
//     with names, plain records, two scalar vectors in turn, fills with an
//     element of the vector and with a text, emplace_n() and append() of a
//     proxy. The blocks taken, the content, and the received copy.
//   - Where the rule starts: the capacity after a resize to c + k elements.
//   - Near the maximum: a vector fills the buffer in steps of one, and the
//     step that does not fit changes nothing.
//   - Storage that does not grow (Explicit): a step that fits exactly is made.
//   - transact(): steps that are rolled back.
//
// Built with and without exceptions (tests/CMakeLists.txt).
#undef NDEBUG
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../xbuffer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

using namespace xbuffer;

struct StepUnit {
    std::int32_t id{};
    XString name;
};
struct StepPoint {
    std::int32_t x{}, y{}, z{};
};
struct StepRoot {
    XVector<StepUnit> units;
    XVector<StepPoint> points;
    XVector<std::int32_t> a, b;
    XVector<XString> words;
};
XBUFFER_RECORD(StepUnit, id, name)
XBUFFER_RECORD(StepPoint, x, y, z)
XBUFFER_RECORD(StepRoot, units, points, a, b, words)
XBUFFER_REGISTER_SCHEMA_NAME(StepRoot, "test.StepRoot")

namespace {
using Buffer = XBuffer<StepRoot>;
constexpr std::uint32_t kCount = 10000;
constexpr int kBlocks = 60;   // doubling from 1 takes about 14; the first small sizes are exact, and a layout trims
constexpr std::string_view kName = "a name longer than ten bytes";

int failures = 0;
void need(bool ok, const char* what, const char* detail = "") {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s %s\n", what, detail);
    ++failures;
}

// How often a vector's capacity changed.
struct Blocks {
    std::uint32_t capacity = 0;
    int taken = 0;
    void see(std::uint32_t now) {
        if (now != capacity) { capacity = now; ++taken; }
    }
};

// The buffer is sound, few blocks were taken, and the received copy holds what `check` says.
template <class Check>
void done(Buffer& b, const Blocks& blocks, const char* what, Check check) {
    need(b.ok(), what, b.error_message());
    if (!b.ok()) return;
    need(blocks.taken <= kBlocks, what, ("took " + std::to_string(blocks.taken) + " blocks").c_str());
    need(b.read(check), what, "content");
    auto copy = Buffer::try_load(b.save_verified(), maximum_capacity(64u << 20));
    need(bool(copy) && copy->read(check), what, "content received");
}

bool numbered(const XVector<std::int32_t>& v, std::int32_t from) {
    if (v.size() != kCount) return false;
    for (std::uint32_t i = 0; i < kCount; ++i)
        if (v[i] != from + std::int32_t(i)) return false;
    return true;
}
bool named(const XVector<StepUnit>& v) {
    return v.size() == kCount && std::all_of(v.begin(), v.end(), [&](const StepUnit& u) {
        return u.id == std::int32_t(&u - v.data()) && u.name == kName;
    });
}

void one_at_a_time_in_edit() {
    {
        auto b = Buffer::create();
        Blocks blocks;
        need(b.edit([&](StepRoot& r) {
            for (std::uint32_t i = 0; i < kCount; ++i) {
                r.units.resize(std::size_t(i) + 1);
                r.units.back().id = std::int32_t(i);
                r.units.back().name = kName;
                blocks.see(r.units.capacity());
            }
        }), "records with names", b.error_message());
        done(b, blocks, "records with names:", [](const StepRoot& r) { return named(r.units); });
    }
    {
        auto b = Buffer::create();
        Blocks points, numbers;
        need(b.edit([&](StepRoot& r) {
            for (std::uint32_t i = 0; i < kCount; ++i) {   // in turn: no block stays the last one
                r.points.resize(std::size_t(i) + 1);
                r.points.back() = {std::int32_t(i), 1, 2};
                r.a.resize(std::size_t(i) + 1);
                r.a.back() = std::int32_t(i);
                r.b.resize(std::size_t(i) + 1);
                r.b.back() = std::int32_t(i) + 7;
                points.see(r.points.capacity());
                numbers.see(r.a.capacity());
            }
        }), "plain records and scalars", b.error_message());
        done(b, points, "plain records:", [](const StepRoot& r) {
            for (std::uint32_t i = 0; i < r.points.size(); ++i)
                if (r.points[i].x != std::int32_t(i) || r.points[i].z != 2) return false;
            return r.points.size() == kCount;
        });
        done(b, numbers, "scalars:", [](const StepRoot& r) { return numbered(r.a, 0) && numbered(r.b, 7); });
    }
    {
        auto b = Buffer::create();
        Blocks units, words;
        need(b.edit([&](StepRoot& r) {
            r.units.resize(1);
            r.units[0].id = 5;
            r.units[0].name = kName;
            for (std::uint32_t i = 1; i < kCount; ++i) {
                r.units.resize(std::size_t(i) + 1, r.units[i / 2]);   // the source lies in the vector
                r.words.resize(i, r.units[i / 3].name.view().substr(2));
                units.see(r.units.capacity());
                words.see(r.words.capacity());
            }
        }), "fills", b.error_message());
        const auto check = [](const StepRoot& r) {
            return r.units.size() == kCount && r.words.size() == kCount - 1 &&
                   std::all_of(r.units.begin(), r.units.end(), [](const StepUnit& u) { return u.id == 5 && u.name == kName; }) &&
                   std::all_of(r.words.begin(), r.words.end(), [](const XString& s) { return s == kName.substr(2); });
        };
        done(b, units, "a fill with an element:", check);
        done(b, words, "a fill with a text:", check);
    }
}

void one_at_a_time_through_proxies() {
    auto b = Buffer::create();
    Blocks units, words, numbers;
    for (std::uint32_t i = 0; i < kCount && b.ok(); ++i) {
        auto r = b.root();
        need(i % 2 == 0 ? r.units().resize(i + 1) : r.units().emplace_n(1) == i, "a proxy's resize()", b.error_message());
        r.units()[i].id() = std::int32_t(i);
        r.units()[i].name() = kName;
        r.a().resize(i + 1);
        r.a().set(i, std::int32_t(i));
        const StepRoot& now = b.plain_root();
        units.see(now.units.capacity());
        numbers.see(now.a.capacity());
    }
    done(b, units, "records through a proxy:", [](const StepRoot& r) { return named(r.units); });
    done(b, numbers, "scalars through a proxy:", [](const StepRoot& r) { return numbered(r.a, 0); });

    auto c = Buffer::create();
    need(c.root().units().append(std::span<const StepUnit>(b.plain_root().units.data(), 1)), "append()", c.error_message());
    for (std::uint32_t i = 1; i < kCount && c.ok(); ++i) {   // one record a call, from another buffer
        c.root().units().append(std::span<const StepUnit>(b.plain_root().units.data() + i, 1));
        words.see(c.plain_root().units.capacity());
    }
    done(c, words, "append() of one record:", [](const StepRoot& r) { return named(r.units); });
}

// The capacity after resize(from + added) of a vector whose capacity is `from`.
template <class Member>
void rule(Member member, const char* what) {
    for (const std::uint32_t from : {1u, 7u, 8u, 9u, 16u, 17u, 100u, 1000u, 4096u}) {
        for (const std::uint32_t added : {1u, from / 9u, (from + 7u) / 8u - 1u, (from + 7u) / 8u, from, 5u * from}) {
            if (added == 0) continue;
            const std::uint32_t count = from + added;
            const std::uint32_t expected = 8u * std::uint64_t(added) < from ? 2u * from : count;
            const std::string at = " " + std::to_string(from) + " + " + std::to_string(added) + ": ";
            std::uint32_t first = 0, plain = 0;
            auto b = Buffer::create(1u << 20);
            need(b.edit([&](StepRoot& r) {
                (r.*member).resize(from);
                first = (r.*member).capacity();
                r.words.resize(3);   // another block after it
                (r.*member).resize(count);
                plain = (r.*member).capacity();
            }), what, b.error_message());
            need(first == from, what, (at + "a first resize takes " + std::to_string(first)).c_str());
            need(plain == expected, what, (at + "capacity " + std::to_string(plain)).c_str());
        }
    }
}

// One vector fills a buffer of 200,000 bytes in steps of one, as far as
// emplace_back() gets (free blocks of its first sizes are left over).
template <class Member>
void to_the_maximum(Member member, std::size_t element, const char* what) {
    constexpr std::size_t maximum = 200000;
    auto b = Buffer::create(4096, maximum_capacity(maximum));
    std::size_t size = 0;
    need(!b.edit([&](StepRoot& r) {
        auto& v = r.*member;
        for (;;) {
            v.resize(size + 1);
            if (v.size() == size) return;   // refused, without exceptions
            ++size;
        }
    }) && b.error() == XErrc::capacity_exceeded, what, b.error_message());
    b.clear_error();
    const std::size_t used = size * element;
    need(used <= maximum && used + 8000 >= maximum, what,
         ("stopped at " + std::to_string(used) + " bytes of " + std::to_string(maximum)).c_str());
    need(b.read([&](const StepRoot& r) { return (r.*member).size() == size; }), what, "size after the refused step");
}

// Storage that stays as it is: no room for the doubled block, room for the step.
void exact_when_no_more_is_there() {
    auto b = Buffer::create(4096, maximum_capacity(1u << 20).with_growth(XGrowPolicy::Explicit));
    constexpr std::uint32_t first = 1000;
    need(b.edit([&](StepRoot& r) { r.points.resize(first); }, first * sizeof(StepPoint) + 64), "Explicit", b.error_message());
    need(b.edit([&](StepRoot& r) { r.words.resize(1); }, 64), "Explicit", b.error_message());
    need(b.edit([&](StepRoot& r) { r.points.resize(first + 1); }, (first + 1) * sizeof(StepPoint) + 64),
         "a step that fits exactly", b.error_message());
    need(b.read([&](const StepRoot& r) { return r.points.size() == first + 1; }), "Explicit: size");
}

void rolled_back() {
    auto b = Buffer::create();
    need(b.edit([](StepRoot& r) {
        r.units.resize(100);
        for (auto& u : r.units) { u.id = std::int32_t(&u - r.units.data()); u.name = kName; }
    }), "the units", b.error_message());
    const auto before = b.save_verified();
    const auto same = [&] {
        const auto old = Buffer::try_load(before);
        return b.read([&](const StepRoot& now) {
            return old->read([&](const StepRoot& was) {
                return now.units.size() == was.units.size() &&
                       std::equal(now.units.begin(), now.units.end(), was.units.begin(),
                                  [](const StepUnit& x, const StepUnit& y) { return x.id == y.id && x.name == y.name.view(); });
            });
        });
    };
    const auto steps = [](auto r) {
        for (std::uint32_t i = 100; i < 300; ++i) {
            r.units().resize(i + 1);
            r.units()[i].name() = kName;
            r.units()[i - 100].id() = -1;
        }
    };
    need(!b.transact([&](auto r) { steps(r); return false; }), "a transaction that returns false");
    need(b.ok() && same(), "steps rolled back", b.error_message());
    need(bool(b.transact([&](auto r) { steps(r); return true; })), "the same steps kept", b.error_message());
    need(b.read([](const StepRoot& r) { return r.units.size() == 300 && r.units[199].id == -1 && r.units[299].name == kName; }),
         "steps kept: content");
}
} // namespace

int main() {
    one_at_a_time_in_edit();
    one_at_a_time_through_proxies();
    rule(&StepRoot::units, "records:");
    rule(&StepRoot::points, "plain records:");
    rule(&StepRoot::a, "scalars:");
    to_the_maximum(&StepRoot::units, sizeof(StepUnit), "records to the maximum:");
    to_the_maximum(&StepRoot::points, sizeof(StepPoint), "plain records to the maximum:");
    to_the_maximum(&StepRoot::a, sizeof(std::int32_t), "scalars to the maximum:");
    exact_when_no_more_is_there();
    rolled_back();
    if (failures) return 1;
    std::puts("test_resize_steps: ok");
    return 0;
}
