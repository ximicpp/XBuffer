// Model fallback reservations for one tail string using public operations.
// These policies are experiments, not options in the library.
#include "xbuffer.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace xbuffer;
using U = std::uint32_t;
struct Entry {
    U id{}, count{};
    XString note;
};
struct Player {
    std::int64_t gold{};
    XString name;
    XVector<Entry> items;
    XMap<U, Entry> bag;
};
XBUFFER_RECORD(Entry, id, count, note)
XBUFFER_RECORD(Player, gold, name, items, bag)
XBUFFER_REGISTER_SCHEMA_NAME(Player, "sample.growth.Player")
using P = XBuffer<Player>;

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "check failed at %d: %s\n", __LINE__, #x);                                 \
            std::exit(2);                                                                                    \
        }                                                                                                    \
    } while (0)

enum class Policy { geometric, exact, half, all };

static void probe(U limit, U chunk, Policy policy) {
    const auto cap = maximum_capacity(limit);
    auto b = P::create(limit, cap);
    auto s = b.root().name();
    // A single string at the tail can use every complete eight-byte block.
    // Its terminator occupies the final byte.
    const U ceiling = ((limit - b.raw().arena()->used_end) & ~7u) - 1u;
    const std::string input(chunk, 'a');
    U done = 0, reserves = 0, first = 0, first_cap = 0, left = 0;
    int other_ok = -1, relayout = -1;
    while (done + chunk <= ceiling) {
        const U need = done + chunk, prev = b.plain_root().name.capacity();
        if (policy != Policy::geometric && prev < need && 2 * prev > ceiling) {
            U request = need;
            if (policy == Policy::half) request = (std::max)(need, prev + (ceiling - prev) / 2);
            if (policy == Policy::all) request = ceiling;
            CHECK(b.edit([&](Player& p) { p.name.reserve(request); }));
            CHECK(b.plain_root().name.capacity() >= need);
            ++reserves;
        }
        if (!s.append(input)) {
            CHECK(policy == Policy::geometric && b.error() == XErrc::capacity_exceeded);
            break;
        }
        done += chunk;
        if (reserves == 1 && !first) {
            first = done;
            first_cap = b.plain_root().name.capacity();
            left = limit - b.raw().arena()->used_end;
            // Replay the first fallback on another owner. Measure the effect
            // on the next field without disturbing the append-only sequence.
            auto other = P::create(limit, cap);
            CHECK(other.edit([&](Player& p) { p.name.reserve(first_cap); }));
            CHECK(other.root().name().assign(std::string(done, 'a')));
            CHECK(other.plain_root().name.capacity() == first_cap);
            const auto epoch = other.raw().epoch();
            other_ok = other.root().items().reserve(8);
            relayout = other.raw().epoch() != epoch;
            CHECK(other.plain_root().name.view() == std::string(done, 'a'));
        }
    }
    CHECK(b.plain_root().name.view() == std::string(done, 'a'));
    CHECK(policy == Policy::geometric || done == ceiling / chunk * chunk);
    const char* labels[] = {"geometric", "exact", "half", "all"};
    std::printf("%u,%u,%s,%u,%u,%u,%u,%u,%d,%d\n", limit, chunk, labels[static_cast<int>(policy)], done,
                reserves, first, first_cap, left, other_ok, relayout);
}

int main() {
    std::puts("max,chunk,policy,appended,fallbacks,first_need,first_capacity,room_after_first,other_ok,other_relayouts");
    for (U limit : {4096, 16384, 65536, 262144})
        for (U chunk : {11, 64, 128, 300, 512, 1000})
            for (auto policy : {Policy::geometric, Policy::exact, Policy::half, Policy::all})
                probe(limit, chunk, policy);
}
