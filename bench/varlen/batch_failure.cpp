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
            trim_stable_cache();
            CHECK(Cache::allocated.load() == 0 && stable_cache_stats().cached_blocks == 0);
            std::printf("%u,%u,ok\n", limit, n);
        }
    }
}
