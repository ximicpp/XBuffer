// Enums as fields, elements and keys. Keys follow the order the enum defines: an
// operator<=> alone (Clang resolves a < b to the rewritten <=>, GCC to the builtin
// <, so the library calls <=> itself) or an operator<.
#include "../xbuffer.hpp"

#include <compare>
#include <cstdint>
#include <iostream>

enum class Weapon : std::uint8_t { sword, bow, staff };
enum class Direction { north, south, east };
enum Color : std::uint16_t { red, green, blue };
enum class Rank : std::uint32_t { low = 1, mid = 2, high = 3 };   // reverse order
std::strong_ordering operator<=>(Rank a, Rank b) noexcept { return std::uint32_t(b) <=> std::uint32_t(a); }
enum class Tier : std::uint32_t { low = 1, high = 2 };
bool operator<(Tier a, Tier b) noexcept { return std::uint32_t(a) < std::uint32_t(b); }

struct Enums {
    Weapon weapon{};
    Color color{};
    xbuffer::XVector<Direction> path;
    xbuffer::XSet<Rank> ranks;
    xbuffer::XMap<Rank, std::int32_t> by_rank;
    xbuffer::XSet<Tier> tiers;
};
XBUFFER_RECORD(Enums, weapon, color, path, ranks, by_rank, tiers)
XBUFFER_REGISTER_SCHEMA_NAME(Enums, "test.Enums")

int failures = 0;
#define CHECK(condition) \
    do { if (!(condition)) { std::cout << "line " << __LINE__ << ": " #condition "\n"; ++failures; } } while (0)

int main() {
    auto buffer = xbuffer::XBuffer<Enums>::create(65536);
    const bool written = buffer.edit([](Enums& e) {
        e.weapon = Weapon::staff;
        e.color = blue;
        e.path.push_back(Direction::north);
        e.path.push_back(Direction::east);
        for (Rank r : {Rank::mid, Rank::low, Rank::high}) {
            e.ranks.insert(r);
            e.by_rank.insert_or_assign(r, std::int32_t(r));
        }
        e.tiers.insert(Tier::high);
        e.tiers.insert(Tier::low);
    });
    CHECK(written);

    const auto wire = buffer.save_verified();
    auto received = xbuffer::XBuffer<Enums>::load(wire);
    CHECK(received.save_verified() == wire);
    received.read([](const Enums& e) {
        CHECK(e.weapon == Weapon::staff && e.color == blue);
        CHECK(e.path.size() == 2 && e.path[1] == Direction::east);
        Rank expected = Rank::high;
        for (Rank r : e.ranks) { CHECK(r == expected); expected = Rank(std::uint32_t(expected) - 1); }
        expected = Rank::high;
        for (const auto& entry : e.by_rank) { CHECK(entry.first == expected); expected = Rank(std::uint32_t(expected) - 1); }
        CHECK(e.ranks.size() == 3 && e.ranks.contains(Rank::mid));
        CHECK(e.by_rank.find(Rank::low) != e.by_rank.end());
        CHECK(*e.tiers.begin() == Tier::low);
    });
    std::cout << "test_enum_support: " << (failures ? "FAILED" : "passed") << "\n";
    return failures != 0;
}
