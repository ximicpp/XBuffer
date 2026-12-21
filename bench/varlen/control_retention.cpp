// Inventory the free proxy controls hidden by live, inactive workers.
// All observation and transfer happen between barrier phases, without timers.
#include "xbuffer.hpp"
#include <algorithm>
#include <array>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <thread>
#include <vector>

namespace {
using Pool = xbuffer::detail::XCtlPool;
using Block = xbuffer::detail::XCtl;
constexpr unsigned workers = 32, batch = 4096 / sizeof(Block), n = workers * batch;

void check(bool ok) {
    if (!ok) std::abort();
}

Block* take() {
    auto* c = Pool::acquire();
    check(c && c->version == c->birth && c->version == c->plain_version &&
          c->acquired == c->birth && !(c->version & 1) && !c->hooks && !c->borrow &&
          !c->core && !c->base && c->sticky == xbuffer::XErrc::ok);
    return c;
}

using Inventory = std::array<Block*, n>;
void give(Block* c) {
    c->sticky = xbuffer::XErrc::capacity_exceeded;
    c->hooks = Block::hook_tx;
    c->settle();
    Pool::release(c);
}

// The controller checks out the already known inventory. A control missing
// on the shared list has to be replaced. Count only first-time addresses.
void run(unsigned demand, bool explicit_trim) {
    std::barrier sync(workers + 1);
    std::vector<std::thread> group;
    std::array<Block*, workers> priming{};
    Inventory first{}, next{};
    for (auto& p : first) p = take();
    std::sort(first.begin(), first.end(), std::less<Block*>{});
    check(std::adjacent_find(first.begin(), first.end()) == first.end());
    for (auto* p : first) give(p);
    xbuffer::trim_stable_cache();

    for (unsigned worker = 0; worker < workers; ++worker) {
        group.emplace_back([&, worker] {
            // For sustained demand, let the controller return each
            // first block. The next request starts with an empty list.
            if (demand == batch) priming[worker] = take();
            sync.arrive_and_wait();
            sync.arrive_and_wait();
            std::array<Block*, batch> owned{};
            for (unsigned i = 0; i < demand; ++i) owned[i] = take();
            for (unsigned i = 0; i < demand; ++i) give(owned[i]);
            if (explicit_trim) xbuffer::trim_stable_cache();
            sync.arrive_and_wait();
            sync.arrive_and_wait();
        });
    }
    sync.arrive_and_wait();
    if (demand == batch) {
        for (auto* c : priming) give(c);
        xbuffer::trim_stable_cache();
    }
    sync.arrive_and_wait();
    sync.arrive_and_wait();
    unsigned fresh = 0;
    for (auto& p : next) {
        p = take();
        fresh += !std::binary_search(first.begin(), first.end(), p, std::less<Block*>{});
    }
    sync.arrive_and_wait();
    for (auto& t : group) t.join();
    std::sort(next.begin(), next.end(), std::less<Block*>{});
    check(std::adjacent_find(next.begin(), next.end()) == next.end());
    for (auto* p : next) give(p);
    xbuffer::trim_stable_cache();
    std::printf("%u,%u,%d,%d,%u,%u\n", workers, demand, int(explicit_trim),
                int(XBUFFER_THREAD_CACHES), fresh, unsigned(fresh * sizeof(Block)));
    const unsigned target = explicit_trim || !XBUFFER_THREAD_CACHES ? 0 : workers * demand;
    check(fresh == target);
}
} // namespace

// Run each case in a fresh process. Spare blocks from an earlier case
// would otherwise change the observed address inventory.
int main(int argc, char** argv) {
    check(argc == 3);
    const auto demand = unsigned(std::atoi(argv[1]));
    check(demand == 1 || demand == batch);
    run(demand, std::atoi(argv[2]) != 0);
}
