// Exercise descriptor recycling with real Win64 Stable mappings under ASan.
#include "xbuffer.hpp"
#include <array>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

struct Root { xbuffer::XString text; };
XBUFFER_RECORD(Root, text)
XBUFFER_REGISTER_SCHEMA_NAME(Root, "test.batch.Budget")
using Buffer = xbuffer::XBuffer<Root>;
using Cache = xbuffer::detail::StableCache;
using U = unsigned;
static_assert(Cache::max_empty == 512 && sizeof(void*) == 8);
#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d\n", __LINE__); std::abort(); } } while (0)

static U empty_local() {
    U n = 0;
    for (auto* p = Cache::local().empty_batches; p; p = p->previous) {
        CHECK(!p->used && !p->bytes && !p->source);
        CHECK(++n <= Cache::max_empty);
    }
    return n;
}

static void exercise(U threads, U n) {
    std::barrier sync(threads);
    std::array<U, 8> counts{};
    std::vector<std::thread> workers;
    std::array<std::vector<Buffer>, 8> survivors;
    U peak = 0;
    for (U id = 0; id < threads; ++id) {
        workers.emplace_back([&, id] {
            auto& v = survivors[id];
            v.reserve(n);
            auto fill = [&](U cap) {
                for (U i = 0; i < n; ++i) {
                    auto& b = v.emplace_back(Buffer::create(256, xbuffer::stable(cap)));
                    CHECK(b.maximum_capacity() == cap && b.plain_root().text.empty());
                    CHECK(b.root().text().assign("check retained tail"));
                }
            };
            fill(960);
            auto stale = v.front().root();
            v.clear();
            CHECK(!stale.valid());
            CHECK(xbuffer::stable_cache_stats().cached_blocks == n);
            sync.arrive_and_wait();
            fill(960);
            CHECK(!stale.valid() && !xbuffer::stable_cache_stats().cached_blocks);
            counts[id] = empty_local();
            sync.arrive_and_wait();
            if (!id) {
                for (auto c : counts) peak += c;
                CHECK(peak && peak <= Cache::max_empty && peak == Cache::empty_count.load());
                CHECK(threads > 1 || peak == Cache::max_empty);
                CHECK(Cache::allocated.load() == threads);
            }
            sync.arrive_and_wait();
            if (id % 2) xbuffer::trim_stable_cache();
            CHECK(empty_local() == (id % 2 ? 0u : counts[id]));
            sync.arrive_and_wait();
            if (!id) {
                U left = 0;
                for (U i = 0; i < threads; i += 2) left += counts[i];
                CHECK(left == Cache::empty_count.load());
            }
            sync.arrive_and_wait();
            // Even threads exit with detached descriptors, while every
            // live buffer survives until its parent destroys it.
        });
    }
    for (auto& t : workers) t.join();
    CHECK(!Cache::empty_count.load() && !Cache::allocated.load());
    for (auto& v : survivors) {
        for (auto& b : v) CHECK(b.plain_root().text.view() == "check retained tail");
        v.clear();
    }
    xbuffer::trim_stable_cache();
    CHECK(!Cache::empty_count.load() && !Cache::allocated.load());
    std::printf("%u,%u,%u,%zu\n", threads, n, peak, sizeof(Cache::Batch));
}

int main() {
    exercise(1, 66000);
    for (int i = 0; i < 4; ++i) exercise(8, 8800);
}
