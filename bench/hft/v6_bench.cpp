// HFT demo, trading plan V6: the state layer at the size of the US options
// market (OPRA, about 1.5 million contracts), on a synthetic market and feed
// (include/hft/v6_gen.hpp). Record only.
//
//   v6_bench --case universe [--shards S]
//   v6_bench --case replay   --shard K --form xo|pool [--periods N]
//   v6_bench --case snapshot --shard K --format xo|zpp [--repeat R] [--at F]
//   v6_bench --case delta    --shard K [--record copy|touches] [--pad-mb M] [--periods N]
//   v6_bench --case rss      [--prefault 0|1]
//   v6_bench --case clone    --shard K --mode none|save|clone|clone_into|fork [--at F] [--after N]
//
// The market: --contracts (1,500,000), --underlyings (5,000), --shards (8),
// --book-share (0.05), --window-s (2), --rate (8e6 messages a second, twice
// that in a burst), --seed (1). Every case prints one JSON line per shard
// (or per run); the digests check that the states agree. Built with -DHFT_IR,
// --ir PHASE makes callgrind count only that phase (measure.hpp).
#include <cstdio>
#include <string>

#include "hft/v6_cases.hpp"

using namespace hft;

int main(int argc, char** argv) {
    Args a;
    for (int i = 1; i + 1 < argc; i += 2) a.kv[argv[i]] = argv[i + 1];
    const std::string kase = a.get("--case", "universe");
    if (kase == "universe") return v6::run_universe(a);
    if (kase == "replay") return v6::run_replay(a);
    if (kase == "snapshot") return v6::run_snapshot(a);
    if (kase == "delta") return v6::run_delta(a);
    if (kase == "rss") return v6::run_rss(a);
    if (kase == "clone") return v6::run_clone(a);
    std::fprintf(stderr, "unknown case %s\n", kase.c_str());
    return 2;
}
