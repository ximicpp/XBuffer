// Exercise different hard limits sharing one cache, with staggered
// replacement and trim while neighbouring slices are still alive.
#include "xbuffer.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace xbuffer;
struct Item { std::uint32_t key{}; XString text; };
XBUFFER_RECORD(Item, key, text)
XBUFFER_REGISTER_SCHEMA_NAME(Item, "sample.density.Item")
using B = XBuffer<Item>;
#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "line %d %s\n", __LINE__, #x); std::abort(); } } while (0)

int main() {
    std::mt19937 gen(16);
    constexpr unsigned limits[] = {191, 192, 193, 447, 448, 449, 959, 960, 961,
                                   1983, 1984, 1985, 4031, 4032, 4033,
                                   8127, 8128, 8129, 65471, 65472, 65473};
    constexpr unsigned count = 1024;
    struct Record {
        B value;
        const char* address{};
        unsigned key{};
        std::string expected;
    };
    std::vector<Record> records(count);
    for (auto& r : records) {
        r.value = B::create();
        NEED(r.value.maximum_capacity() == XBufferCore::DEFAULT_MAXIMUM_CAPACITY);
        r.address = r.value.raw().data();
    }
    auto verify = [](Record& r) {
        NEED(r.value.raw().data() == r.address && r.value.root().key().get() == r.key &&
             r.value.plain_root().text.view() == r.expected);
    };
    for (unsigned j = 1; j <= 50000; ++j) {
        auto& r = records[gen() % count];
        verify(r);
        const auto limit = limits[gen() % std::size(limits)];
        auto old = r.value.root();
        r.value = B::create(128, stable(limit));
        NEED(!old.valid() && r.value.ok() && r.value.maximum_capacity() == limit &&
             !r.value.plain_root().key && r.value.plain_root().text.empty());
        r.address = r.value.raw().data();
        r.key = j;
        r.value.root().key() = j;
        r.expected.assign(limit - 160, static_cast<char>('a' + j % 26));
        auto text = r.value.root().text();
        NEED(text.assign(r.expected));
        if (j % 7 == 0) {
            auto tx = r.value.transact([](auto root) {
                root.text().clear();
                root.key() = 0;
                return false;
            });
            NEED(!tx && text.copy() == r.expected);
        }
        if (j % 41 == 0) {
            NEED(r.value.set_maximum_capacity(limit >= 8192 ? 131008u : 8192u) && !text.valid());
            r.address = r.value.raw().data();
        }
        if (j % 277 == 0) {
            trim_stable_cache();
            NEED(!stable_cache_stats().cached_blocks);
            for (auto& owner : records) verify(owner);
        }
        verify(r);
    }
    records.clear();
    trim_stable_cache();
    NEED(!detail::StableCache::allocated.load());
    std::puts("50000 mixed replacements passed");
}
