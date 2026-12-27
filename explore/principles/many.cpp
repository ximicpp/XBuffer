// For the rewrite with and without aligned.patch: a server that holds many small objects, what they take in memory and time.
// And the price of addresses instead of distances: every head of a character that arrives has to change.
#include "frame.hpp"

#include "characters.hpp"

#include <cstdio>
#include <cstring>
#include <random>

using bench::cell;
using bench::need;
using bench::Object;

struct Building {
    std::uint32_t id, level;
    std::uint64_t owner;
    xbuffer::XString name;
    xbuffer::XVector<std::uint32_t> workers;
};
XBUFFER_RECORD(Building, id, level, owner, name, workers)
XBUFFER_MESSAGE(Building, "bench.Building")

namespace {

long status(const char* name) {
    std::FILE* const file = std::fopen("/proc/self/status", "r");
    char line[256];
    long value = 0;
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (std::strncmp(line, name, std::strlen(name)) == 0) {
            value = std::atol(line + std::strlen(name));
        }
    }
    std::fclose(file);
    return value;
}

namespace image = xbuffer::image;
// Every head gets the address of its block instead of the distance, or another one: the same work.
std::uint32_t walk(std::byte* element, std::uint32_t count, const image::Table& table, std::uint64_t by) {
    std::uint32_t heads = 0;
    for (; count != 0; --count, element += table.size) {
        for (const image::Slot *slot = table.slots, *const end = slot + table.slot_count; slot != end; ++slot) {
            image::Head& head = *image::object_at<image::Head>(element + slot->offset);
            if (head.in_block()) {
                std::byte* const data = head.data();
                head.set_word(head.word() + by);
                ++heads;
                if (!slot->plain) {
                    heads += walk(data, head.size, *slot->element, by);
                }
            }
        }
    }
    return heads;
}

}  // namespace

void cells() {
    constexpr std::size_t COUNT = 4000;
    if (bench::gMode == bench::Mode::list || bench::gCell == "many.level" || bench::gCell == "many.workers") {
        const long memory = status("VmRSS:"), tables = status("VmPTE:");
        std::vector<Object<Building>> objects;
        objects.reserve(COUNT);
        for (std::size_t i = 0; i != COUNT; ++i) {
            objects.emplace_back().edit([&](Building& b) {
                b.id = static_cast<std::uint32_t>(i);
                b.name = "Building_with_a_longer_name";
                for (std::uint32_t k = 0; k != 8; ++k) {
                    b.workers.push_back(k);
                }
            });
        }
        std::fprintf(stderr, "%ld bytes and %ld bytes of page tables for each of %zu objects of %zu bytes\n",
                     (status("VmRSS:") - memory) * 1024 / static_cast<long>(COUNT),
                     (status("VmPTE:") - tables) * 1024 / static_cast<long>(COUNT), COUNT, objects[0].image_bytes());
        std::mt19937 random(5);
        std::vector<std::uint32_t> order(1 << 16);
        for (std::uint32_t& x : order) {
            x = random() % COUNT;
        }
        cell("many.level", [&](std::size_t i) { objects[order[i & 0xffff]].edit([](Building& b) { b.level += 1; }); });
        cell("many.workers", [&](std::size_t i) {
            objects[order[i & 0xffff]].edit([&](Building& b) { b.workers[i & 7] += static_cast<std::uint32_t>(b.name.size()); });
        });
    }
    if (bench::gMode == bench::Mode::list || bench::gCell == "addresses.set") {
        std::vector<Object<model::RichCharacter>> objects;
        for (std::uint64_t seed = 0; seed != 16; ++seed) {
            const plain::RichCharacter data = bench::RichGenerator(9000 + seed).make();
            objects.emplace_back().edit([&](model::RichCharacter& c) { bench::fill(c, data, true); });
        }
        std::uint64_t by = 0;
        std::uint32_t heads = 0;
        cell("addresses.set", [&](std::size_t i) {
            bench::keep(&by);
            objects[i % 16].edit([&](model::RichCharacter& c) {
                heads = walk(image::bytes_at(&c), 1, image::MessageLayout<model::RichCharacter>::TABLE, by);
            });
        });
        std::fprintf(stderr, "%u heads\n", heads);
    }
}
