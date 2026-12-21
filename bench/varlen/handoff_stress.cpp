// Six workers alternate exclusive access to three batches of dirty owners.
// Race sender trim, statistics and thread exit against claims by other threads.
#include "xbuffer.hpp"
#include <algorithm>
#include <atomic>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <memory>
#include <string>
using namespace xbuffer;
struct Rec {
    int value;
    XString text;
    XVector<int> a;
};
XBUFFER_RECORD(Rec, value, text, a)
XBUFFER_REGISTER_SCHEMA_NAME(Rec, "checks.Shared")
using B = XBuffer<Rec>;
using C = detail::StableCache;
void need(bool v) {
    if (!v)
        std::abort();
}
int main(int argc, char **argv) {
    const int runs = argc > 1 ? std::atoi(argv[1]) : 4;
    std::atomic<unsigned long long> hits = 0, used = 0;
    for (int run = 0; run < runs; ++run) {
        std::vector<B> x[3];
        std::thread workers[6];
        std::barrier phase(6);
        constexpr unsigned rounds = 20;
        for (unsigned i = 0; i < 6; ++i)
            workers[i] = std::thread([&, i] {
                auto &pool = x[i % 3];
                if (i < 3)
                    pool.reserve(1000);
                for (unsigned j = 0; j < rounds; ++j) {
                    unsigned id = i % 3;
                    unsigned count = 256 + 128 * ((id * 5 + run + j) % 6) + 2;
                    unsigned max = j < 8 ? 0 : j < 12 ? 960 : j < 16 ? ((id + run) % 2 ? 448 : 960) : 0;
                    if (i < 3) {
                        if (j % 5 == 4) {
                            detail::fail_next_vm_operation(detail::VmOperation::Reserve);
                            need(!B::try_create());
                        }
                        for (unsigned k = 0; k < count; ++k) {
                            auto &b = pool.emplace_back(max ? B::create(256, stable(max)) : B::create());
                            need(b.ok() && b.plain_root().value == 0 && b.plain_root().text.empty() &&
                                 b.plain_root().a.empty());
                            for (auto u = b.raw().arena()->used_end; u < b.get_size(); ++u)
                                need(!b.raw().data()[u]);
                            b.root().value() = k + run + 1;
                            need(b.root().text().assign("multi"));
                            need(b.root().a().push_back(int(j + id + 1)));
                            if (!max && (k % 73) == 0) {
                                auto *base = b.raw().data();
                                need(b.grow(5000) && base == b.raw().data());
                            }
                        }
                        used += count;
                    } else {
                        for (int trial = 0; trial < 8; ++trial) {
                            auto c = stable_cache_stats();
                            need(c.cached_blocks <= C::max_units * 128 + 1);
                            if ((run + j + id) % 4 == 0)
                                trim_stable_cache();
                            std::this_thread::yield();
                        }
                    }
                    phase.arrive_and_wait();
                    if (i >= 3) {
                        auto stale = pool.front().root();
                        for (unsigned k = 0; k < count; ++k) {
                            auto &b = pool[k];
                            need(b.plain_root().value == int(k + run + 1) &&
                                 b.plain_root().text.view() == "multi");
                            need(b.plain_root().a[0] == int(j + id + 1));
                        }
                        pool.clear();
                        need(!stale.valid());
                    } else if ((j + i) % 3 == 0)
                        trim_stable_cache();
                    phase.arrive_and_wait();
                }
                hits += stable_cache_stats().hits;
                if ((run + i) % 2 == 0)
                    trim_stable_cache();
            });
        for (auto &t : workers)
            t.join();
        need(!C::allocated.load() && !C::advertised.load() && !C::offered);
    }
    need(hits.load() > 0);
    std::printf("waves %d threads 6 iterations 20 checked %llu hits %llu remaining %u\n", runs, used.load(),
                hits.load(), C::allocated.load());
}
