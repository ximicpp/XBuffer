// Fixed messages: their bytes, what view_fixed() takes and refuses on each link, and that an untrusted one agrees with
// load() on every byte of a record.
#include "support.hpp"

#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fight {

enum class Weapon : std::uint8_t { bow, sword };
struct Place {
    std::uint8_t floor;
    std::uint16_t x;
    std::uint8_t y;
};
struct Hit {
    std::uint8_t kind;
    std::uint64_t target;
    bool critical;
    Weapon weapon;
    float damage;
    std::array<bool, 3> effects;
    char grade;
    xbuffer::XOptional<std::uint32_t> combo;
    std::array<Place, 2> places;
    xbuffer::XOptional<Place> thrown_to;
    xbuffer::XSpare<5> rest;
};
// Behind kind and weapon, in and behind each of the three places, and behind rest.
constexpr std::size_t PADDING_OF_HIT[] = {1, 2, 3, 4, 5, 6, 7, 18, 19, 37, 41, 43, 47, 49, 53, 61, 62, 63};
static_assert(sizeof(Place) == 6 && sizeof(Hit) == 64);

// One line of versions, without padding.
struct Move1 {
    std::uint32_t unit;
    xbuffer::XSpare<12> rest;
};
struct Move2 {
    std::uint32_t unit;
    xbuffer::XOptional<std::uint16_t> speed;
    bool run;
    xbuffer::XSpare<7> rest;
};

struct Emote {  // stands at every address
    std::uint8_t number;
    bool loud;
};
struct Inventory {
    std::array<xbuffer::XOptional<std::uint32_t>, 300> slots;
};

}  // namespace fight

XBUFFER_RECORD(fight::Place, floor, x, y)
XBUFFER_RECORD(fight::Hit, kind, target, critical, weapon, damage, effects, grade, combo, places, thrown_to, rest)
XBUFFER_RECORD(fight::Move1, unit, rest)
XBUFFER_RECORD(fight::Move2, unit, speed, run, rest)
XBUFFER_RECORD(fight::Emote, number, loud)
XBUFFER_RECORD(fight::Inventory, slots)
XBUFFER_EVOLVES(fight::Move2, fight::Move1)
XBUFFER_MESSAGE(fight::Hit, "fight.Hit")
XBUFFER_MESSAGE(fight::Move1, "fight.Move")
XBUFFER_MESSAGE(fight::Move2, "fight.Move")
XBUFFER_CLIENT_MESSAGE(fight::Emote, "fight.Emote")
XBUFFER_MESSAGE(fight::Inventory, "fight.Inventory")

namespace {

using namespace fight;
using xbuffer::fixed_size, xbuffer::view_fixed, xbuffer::write_fixed, xbuffer::XLink;

constexpr std::size_t HEADER = 16;

template <class T>
struct Message {
    alignas(8) std::array<std::byte, fixed_size<T>> bytes{};

    explicit Message(const T& value) { EXPECT(write_fixed(std::span(bytes), value) == bytes.size()); }
    const T* view(XLink link) const {
        return link == XLink::trusted ? view_fixed<XLink::trusted, T>(bytes) : view_fixed<XLink::untrusted, T>(bytes);
    }
    bool taken() const { return view(XLink::trusted) != nullptr && view(XLink::untrusted) != nullptr; }
    bool refused() const { return view(XLink::trusted) == nullptr && view(XLink::untrusted) == nullptr; }
};

Hit some_hit() {
    Hit hit{};
    hit.kind = 3;
    hit.target = 0x0102'0304'0506'0708;
    hit.critical = true;
    hit.weapon = Weapon::sword;
    hit.damage = 2.5F;
    hit.effects = {true, false, true};
    hit.grade = 'A';
    hit.combo = 9;
    hit.places = {Place{1, 2, 3}, Place{4, 5, 6}};
    hit.thrown_to = Place{7, 8, 9};
    hit.rest.bytes[4] = xbuffer::XSpare<5>::Byte{10};
    return hit;
}

void bytes_of_a_message() {
    // unit 0x11223344, speed 0x0506 and its `has`, run, and an XSpare.
    const std::string_view record("\x44\x33\x22\x11\x06\x05\1\0\1\0\0\0\0\0\0\0", 16);
    Move2 move{};
    move.unit = 0x1122'3344;
    move.speed = 0x0506;
    move.run = true;
    std::string expected("XF\1\0\x10\0\0\0", 8);
    for (int i = 0; i != 8; ++i) {
        expected += static_cast<char>(xbuffer::fingerprint<Move2>() >> 8 * i);
    }
    expected += record;
    const Message<Move2> message(move);
    EXPECT(std::string_view(reinterpret_cast<const char*>(message.bytes.data()), message.bytes.size()) == expected);
    static_assert(fixed_size<Move2> == HEADER + 16);
}

void round_trip() {
    const Message<Hit> message(some_hit());
    for (const XLink link : {XLink::trusted, XLink::untrusted}) {
        const Hit* const hit = message.view(link);
        REQUIRE(hit != nullptr);
        EXPECT(static_cast<const void*>(hit) == message.bytes.data() + HEADER);
        EXPECT(hit->kind == 3 && hit->target == 0x0102'0304'0506'0708 && hit->critical && hit->weapon == Weapon::sword);
        EXPECT(hit->damage == 2.5F && hit->effects[0] && !hit->effects[1] && hit->effects[2] && hit->grade == 'A');
        EXPECT(hit->combo && *hit->combo == 9 && hit->places[1].floor == 4 && hit->places[1].x == 5);
        EXPECT(hit->thrown_to && hit->thrown_to->y == 9 && hit->rest.bytes[4] == xbuffer::XSpare<5>::Byte{10});
    }
    EXPECT(Message<Hit>(Hit{}).taken());
    EXPECT(Message<Emote>(Emote{5, true}).taken());

    Inventory inventory{};
    inventory.slots[299] = 7;
    Message<Inventory> large(inventory);
    EXPECT(large.taken() && *large.view(XLink::untrusted)->slots[299] == 7);
    large.bytes[HEADER + 298 * 8] = std::byte{1};  // a value in a slot that has none
    EXPECT(large.view(XLink::untrusted) == nullptr && large.view(XLink::trusted) != nullptr);
}

void places_and_sizes() {
    const Hit hit = some_hit();
    alignas(8) std::array<std::byte, fixed_size<Hit> + 16> memory;
    memory.fill(std::byte{0x55});
    for (std::size_t size = 0; size != fixed_size<Hit>; ++size) {
        EXPECT(write_fixed(std::span(memory).first(size), hit) == 0);
    }
    EXPECT(std::all_of(memory.begin(), memory.end(), [](std::byte b) { return b == std::byte{0x55}; }));

    // It writes anywhere, and no more than it says.
    const Message<Hit> message(hit);
    for (std::size_t at = 0; at != 8; ++at) {
        memory.fill(std::byte{0x55});
        const std::span<std::byte> out = std::span(memory).subspan(at);
        EXPECT(write_fixed(out, hit) == fixed_size<Hit>);
        EXPECT(std::equal(message.bytes.begin(), message.bytes.end(), out.begin()));
        EXPECT(out[fixed_size<Hit>] == std::byte{0x55} && (at == 0 || memory[at - 1] == std::byte{0x55}));
        // It reads where the value can lie.
        const xbuffer::XBytes bytes = out.first(fixed_size<Hit>);
        EXPECT((view_fixed<XLink::trusted, Hit>(bytes) != nullptr) == (at == 0));
        EXPECT((view_fixed<XLink::untrusted, Hit>(bytes) != nullptr) == (at == 0));
    }
    for (const std::size_t size : {std::size_t{0}, HEADER, fixed_size<Hit> - 1, fixed_size<Hit> + 1, fixed_size<Hit> + 8}) {
        write_fixed(std::span(memory), hit);
        const xbuffer::XBytes bytes = std::span(memory).first(size);
        EXPECT((view_fixed<XLink::trusted, Hit>(bytes)) == nullptr);
        EXPECT((view_fixed<XLink::untrusted, Hit>(bytes)) == nullptr);
    }
    EXPECT((view_fixed<XLink::untrusted, Hit>({})) == nullptr);
}

void wrong_header() {
    Message<Hit> message(some_hit());
    for (std::size_t bit = 0; bit != HEADER * 8; ++bit) {
        test::gWhere = "bit " + std::to_string(bit);
        const std::byte flip{static_cast<unsigned char>(1 << bit % 8)};
        message.bytes[bit / 8] ^= flip;
        EXPECT(message.refused());
        message.bytes[bit / 8] ^= flip;
    }
    test::gWhere.clear();
    EXPECT(message.taken());
}

// Whatever stood in the memory of a value does not leave the program with it.
void padding_is_not_sent() {
    alignas(Hit) std::array<std::byte, sizeof(Hit)> memory;
    memory.fill(std::byte{0xee});
    const Hit clean = some_hit();
    Hit* const hit = new (memory.data()) Hit;
    // Field by field, which leaves the padding alone.
    hit->kind = clean.kind;
    hit->target = clean.target;
    hit->critical = clean.critical;
    hit->weapon = clean.weapon;
    hit->damage = clean.damage;
    hit->effects = clean.effects;
    hit->grade = clean.grade;
    std::memcpy(&hit->combo, &clean.combo, sizeof(hit->combo));
    for (std::size_t i = 0; i != 2; ++i) {
        hit->places[i].floor = clean.places[i].floor;
        hit->places[i].x = clean.places[i].x;
        hit->places[i].y = clean.places[i].y;
    }
    std::memcpy(&hit->thrown_to, &clean.thrown_to, sizeof(hit->thrown_to));
    hit->rest = clean.rest;
    EXPECT(memory[1] == std::byte{0xee} && memory[sizeof(Hit) - 1] == std::byte{0xee});
    const Message<Hit> from_dirty(*hit);
    const Message<Hit> from_clean(clean);
    EXPECT(from_dirty.bytes == from_clean.bytes);
    for (const std::size_t at : PADDING_OF_HIT) {
        EXPECT(from_dirty.bytes[HEADER + at] == std::byte{0});
    }
}

// Every value of every byte: an untrusted view_fixed() takes the record if load() takes it as an ordinary message and its
// padding is 0.
template <class T>
void every_byte(const T& value, std::span<const std::size_t> padding = {}) {
    const xbuffer::XReceiver<XLink::untrusted> receiver(1 << 20);
    xbuffer::XBuffer<T> buffer;
    EXPECT(buffer.edit([&](T& root) { root = value; }));
    std::string ordinary;
    REQUIRE(buffer.pack(ordinary));
    Message<T> message(value);
    std::vector<std::uint64_t> aligned(ordinary.size() / 8);
    std::byte* const record = reinterpret_cast<std::byte*>(aligned.data()) + 32;
    std::memcpy(aligned.data(), ordinary.data(), ordinary.size());
    std::memcpy(record, message.bytes.data() + HEADER, sizeof(T));

    int refused = 0;
    for (std::size_t at = 0; at != sizeof(T); ++at) {
        const bool is_padding = std::find(padding.begin(), padding.end(), at) != padding.end();
        const std::byte before = record[at];
        for (int bits = 0; bits != 256; ++bits) {
            test::gWhere = "byte " + std::to_string(at) + ", value " + std::to_string(bits);
            record[at] = message.bytes[HEADER + at] = std::byte{static_cast<unsigned char>(bits)};
            const bool loads = bool(receiver.load(buffer, std::as_bytes(std::span(aligned))));
            const bool taken = message.view(XLink::untrusted) != nullptr;
            EXPECT(taken == (loads && (!is_padding || bits == 0)));
            EXPECT(message.view(XLink::trusted) != nullptr);
            refused += !taken;
        }
        record[at] = message.bytes[HEADER + at] = before;
    }
    test::gWhere.clear();
    std::printf("%d of %d values refused\n", refused, static_cast<int>(sizeof(T)) * 256);
}

void versions() {
    Move1 old{};
    old.unit = 5;
    Message<Move1> from_old(old);
    const Move2* const later = view_fixed<XLink::untrusted, Move2>(from_old.bytes);
    REQUIRE(later != nullptr);
    EXPECT(later->unit == 5 && !later->speed && !later->run);

    Move2 move{};
    move.unit = 6;
    move.speed = 7;
    const Message<Move2> from_new(move);
    const Move1* const earlier = view_fixed<XLink::untrusted, Move1>(from_new.bytes);
    REQUIRE(earlier != nullptr);
    const Message<Move1> passed_on(*earlier);
    EXPECT(passed_on.bytes == from_new.bytes);

    from_old.bytes[HEADER + 8] = std::byte{2};  // Move2::run
    EXPECT(from_old.taken());
    EXPECT((view_fixed<XLink::untrusted, Move2>(from_old.bytes)) == nullptr);
}

}  // namespace

int main() {
    bytes_of_a_message();
    round_trip();
    places_and_sizes();
    wrong_header();
    padding_is_not_sent();
    every_byte(some_hit(), PADDING_OF_HIT);
    every_byte(Hit{}, PADDING_OF_HIT);
    every_byte(Move2{});
    every_byte(Emote{});
    versions();
    return test::finish("test_fixed");
}
