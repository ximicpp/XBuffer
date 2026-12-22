// Run via batch_failure.py. Only its private copy of the VM header
// redirects descriptor allocation to the refusal below.
#include <cstdio>
#include <cstdlib>
#include <vector>

static bool refuse_descriptor = false;
static unsigned attempts = 0;
#include "xbuffer.hpp"

struct Root { xbuffer::XString s; };
XBUFFER_RECORD(Root, s)
XBUFFER_REGISTER_SCHEMA_NAME(Root, "test.batch.Root")
using Buffer = xbuffer::XBuffer<Root>;
using Cache = xbuffer::detail::StableCache;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "failed line %d\n", __LINE__); std::abort(); } } while (0)

int main() {
    using namespace xbuffer;
    for (auto limit : {256u, 960u, 4194240u}) {
        for (unsigned n : {2u, 130u, 264u}) {
            trim_stable_cache();
            CHECK(Cache::allocated.load() == 0);
            std::vector<Buffer> live;
            live.reserve(n);
            auto fill = [&] {
                for (unsigned i = 0; i < n; ++i) {
                    auto& v = live.emplace_back(Buffer::create(256, stable(limit)));
                    CHECK(v.ok() && v.root().s().empty());
                    CHECK(v.root().s().assign("check this value now"));
                }
            };
            fill();
            auto first = live.front().root();
            refuse_descriptor = true;
            attempts = 0;
            live.clear();
            refuse_descriptor = false;
            CHECK(!first.valid() && attempts == n - 1);
            CHECK(Cache::allocated.load() == 0 && stable_cache_stats().cached_blocks == 1);
            fill();
            CHECK(!first.valid());
            live.clear();
            CHECK(stable_cache_stats().cached_blocks == n && Cache::allocated.load() > 0);
            fill();
            const auto spare = (n - 2) / Cache::per_batch;
            CHECK(Cache::empty_count.load() == spare);
            // Reuse the attached head and the drained descriptors. Even
            // when upstream allocation would fail, all mappings fit.
            refuse_descriptor = true;
            attempts = 0;
            live.clear();
            refuse_descriptor = false;
            CHECK(attempts == 0 && !first.valid() && Cache::empty_count.load() == 0);
            CHECK(stable_cache_stats().cached_blocks == n);
            fill();
            trim_stable_cache();
            CHECK(Cache::empty_count.load() == 0 && live.front().plain_root().s.view() == "check this value now");
            live.clear();
            trim_stable_cache();
            CHECK(Cache::allocated.load() == 0 && stable_cache_stats().cached_blocks == 0);
            std::printf("%u,%u,ok\n", limit, n);
        }
    }

    // A drained descriptor describes no mapping. Reuse two of them
    // across a change of maximum, stride and enabled page count.
    for (bool reverse : {false, true}) {
        auto populate = [](unsigned n, unsigned limit) {
            std::vector<Buffer> owners;
            owners.reserve(n);
            for (unsigned i = 0; i < n; ++i) {
                auto& b = owners.emplace_back(Buffer::create(limit == 960 ? 256 : 4096, stable(limit)));
                CHECK(b.maximum_capacity() == limit && b.plain_root().s.empty());
                CHECK(b.root().s().assign("fresh data"));
            }
            return owners;
        };
        const unsigned old_limit = reverse ? 960 : 4194240;
        const unsigned new_limit = reverse ? 4194240 : 960;
        // An 8 KiB opening hits the 512 KiB batch byte limit at 64
        // entries. A small slice hits the 128-entry limit first.
        const unsigned old_n = 2 * (old_limit == 960 ? 128u : 64u) + 2;
        const unsigned new_n = (new_limit == 960 ? 128u : 64u) + 2;
        auto first = populate(old_n, old_limit);
        first.clear();
        first = populate(old_n, old_limit);
        CHECK(Cache::empty_count.load() == 2);
        auto second = populate(new_n, new_limit);
        const auto open = second.front().raw().accessible_bytes();
        const auto mapped = second.front().raw().mapped_bytes();
        attempts = 0;
        refuse_descriptor = true;
        second.clear();
        refuse_descriptor = false;
        CHECK(attempts == 0 && !Cache::empty_count.load());
        const auto idle = stable_cache_stats();
        CHECK(idle.cached_blocks == new_n && idle.cached_mapped_bytes == mapped * new_n);
        CHECK(idle.cached_accessible_bytes == open * new_n);
        second = populate(new_n, new_limit);
        CHECK(!stable_cache_stats().cached_blocks && Cache::empty_count.load() == 1);
        for (auto& b : second)
            CHECK(b.raw().accessible_bytes() == open && b.raw().mapped_bytes() == mapped);
        trim_stable_cache();
        CHECK(first.front().plain_root().s.view() == "fresh data");
        first.clear();
        second.clear();
        trim_stable_cache();
        CHECK(!Cache::empty_count.load() && !Cache::allocated.load());
    }
}
