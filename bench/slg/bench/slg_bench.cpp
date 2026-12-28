// The server of a strategy game and its clients, once per format.
//
//   slg_bench --mode verify [--scale S|M|L] [--cycles 2] [--formats a,b,...]
//       Every format has to end in the same state of the game after every cycle. Prints the sizes of the messages.
//   slg_bench --mode bench --out raw.jsonl [--scale M] [--cycles 41] [--seed N] [--formats ...]
//       One JSON line per cycle, format and key. The first cycle warms up. The formats take turns in a random order.
//   slg_bench --mode proc --out proc.jsonl [--scale M] [--cycles 11] --formats <one format>
//       Linux only: what the process takes, from /proc/self. One format per process.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include "runner.hpp"
#include "slg/view.hpp"
#include "std_runner.hpp"
#if SLG_WITH_XBUFFER
#include "xbuffer_runner.hpp"
#endif
#if SLG_WITH_CEREAL
#include "cereal_format.hpp"
#endif
#if SLG_WITH_PROTOBUF
#include "protobuf_format.hpp"
#endif
#if SLG_WITH_FLATBUFFERS
#include "flatbuffers_format.hpp"
#endif
#if SLG_WITH_ZPP_BITS
#include "zpp_bits_format.hpp"
#endif
#if SLG_WITH_CISTA
#include "cista_runner.hpp"
#endif

using namespace slg;

namespace {

std::unique_ptr<Runner> make_runner(const std::string& name) {
#if SLG_WITH_XBUFFER
    if (name == "xbuffer") return std::make_unique<XBufferRunner<ToPlayers::image>>();
    if (name == "xbuffer_packed") return std::make_unique<XBufferRunner<ToPlayers::packed>>();
#endif
#if SLG_WITH_CEREAL
    if (name == "cereal") return std::make_unique<StdRunner<CerealFormat>>();
#endif
#if SLG_WITH_PROTOBUF
    if (name == "protobuf") return std::make_unique<StdRunner<ProtobufFormat>>();
#endif
#if SLG_WITH_FLATBUFFERS
    if (name == "flatbuffers") return std::make_unique<StdRunner<FlatBuffersFormat>>();
    if (name == "flatbuffers_noverify") return std::make_unique<StdRunner<FlatBuffersFormatT<false>>>();
#endif
#if SLG_WITH_ZPP_BITS
    if (name == "zpp_bits") return std::make_unique<StdRunner<ZppBitsFormat>>();
#endif
#if SLG_WITH_CISTA
    if (name == "cista") return std::make_unique<CistaRunner<cista::mode::DEEP_CHECK>>();
    if (name == "cista_unchecked") return std::make_unique<CistaRunner<cista::mode::CAST>>();
#endif
    return nullptr;
}

std::string all_formats() {
    std::string all;
    for (const char* name : {"xbuffer", "xbuffer_packed", "cereal", "protobuf", "flatbuffers", "zpp_bits", "cista"})
        if (make_runner(name)) all += (all.empty() ? "" : ",") + std::string(name);
    return all;
}

void print_sizes(const std::vector<std::unique_ptr<Runner>>& runners, const std::vector<CycleStats>& stats) {
    std::printf("\nbytes per message, in the last cycle\n%-20s", "");
    for (const auto& r : runners) std::printf(" %14s", r->name().c_str());
    for (const auto& [key, unused] : stats[0].traffic) {
        std::printf("\n%-20s", key.c_str());
        for (const auto& st : stats) {
            const Traffic& t = st.traffic.at(key);
            std::printf(" %14.0f", double(t.bytes) / double(t.messages));
        }
    }
    std::printf("\n");
}

// Bytes, from the fields of /proc/self/status that have kB. -1 where there is no /proc.
struct ProcessMemory { long long rss = -1, page_tables = -1; };
ProcessMemory process_memory() {
    ProcessMemory m;
    std::ifstream status("/proc/self/status");
    for (std::string line; std::getline(status, line);) {
        if (line.starts_with("VmRSS:")) m.rss = std::atoll(line.c_str() + 6) * 1024;
        if (line.starts_with("VmPTE:")) m.page_tables = std::atoll(line.c_str() + 6) * 1024;
    }
    return m;
}

int fail(const std::string& message) { std::cerr << message << "\n"; return 2; }

} // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> options{{"--mode", "verify"}, {"--scale", "S"}, {"--seed", "20261021"},
                                               {"--cycles", ""},     {"--formats", ""}, {"--out", ""}};
    for (int i = 1; i < argc; i += 2) {
        const auto it = options.find(argv[i]);
        if (it == options.end() || i + 1 == argc) return fail(std::string("unknown argument, or no value: ") + argv[i]);
        it->second = argv[i + 1];
    }
    const std::string &mode = options["--mode"], &out = options["--out"];
    const uint64_t seed = std::stoull(options["--seed"]);
    const Scale* sc = find_scale(options["--scale"]);
    if (!sc) return fail("unknown scale " + options["--scale"]);
    const bool verify = mode == "verify", bench = mode == "bench", proc = mode == "proc";
    if (!verify && !bench && !proc) return fail("unknown mode " + mode);
    if (!verify && out.empty()) return fail("--out is required in mode " + mode);
    const int cycles = !options["--cycles"].empty() ? std::stoi(options["--cycles"]) : verify ? 2 : proc ? 11 : 41;

    std::vector<std::unique_ptr<Runner>> runners;
    std::stringstream names(options["--formats"].empty() ? all_formats() : options["--formats"]);
    for (std::string name; std::getline(names, name, ',');) {
        auto r = make_runner(name);
        if (!r) return fail("format not built: " + name + " (built: " + all_formats() + ")");
        r->setup(*sc, seed);
        runners.push_back(std::move(r));
    }
    if (runners.empty()) return fail("no formats");
    std::ofstream rows;
    if (!verify) rows.open(out);

    std::vector<std::size_t> order(runners.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    Rng shuffle(mix_seed(seed, 0x0d3e));
    std::vector<CycleStats> stats;
    int mismatches = 0;
    for (int cycle = 0; cycle < cycles; ++cycle) {
        for (std::size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[std::size_t(shuffle.below(int(i)))]);
        stats.assign(runners.size(), {});
        for (std::size_t i : order) {
            try {
                runners[i]->run_cycle(cycle, stats[i]);
            } catch (const std::exception& e) {
                return fail("cycle " + std::to_string(cycle) + " " + runners[i]->name() + ": " + e.what());
            }
        }
        const uint64_t state = runners[0]->world_digest();
        for (std::size_t i = 0; i < runners.size(); ++i) {
            const uint64_t own = i ? runners[i]->world_digest() : state;
            const bool same = own == state && stats[i].read_sum == stats[0].read_sum;
            mismatches += !same;
            if (verify || !same)
                std::printf("cycle %d %-14s state=%016llx reads=%016llx%s\n", cycle, runners[i]->name().c_str(),
                            static_cast<unsigned long long>(own), static_cast<unsigned long long>(stats[i].read_sum),
                            same ? "" : "  <-- MISMATCH");
        }
        if (!bench) continue;
        for (std::size_t i = 0; i < runners.size(); ++i) {
            const auto row = [&](const std::string& key, const char* what, auto value) {
                rows << "{\"cycle\":" << cycle << ",\"format\":\"" << runners[i]->name() << "\",\"metric\":\"" << key << "\",\""
                     << what << "\":" << value << "}\n";
            };
            for (const auto& [key, ns] : stats[i].ns) row(key, "ns", ns);
            for (const auto& [key, traffic] : stats[i].traffic) row(key, "bytes", traffic.bytes);
        }
    }
    if (proc) {
        const ProcessMemory m = process_memory();
        if (m.rss < 0 || m.page_tables < 0) return fail("--mode proc needs /proc/self/status");
        for (const auto& [key, bytes] : {std::pair("rss", m.rss), std::pair("pte", m.page_tables)})
            rows << "{\"format\":\"" << runners[0]->name() << "\",\"metric\":\"PROC." << key << "\",\"bytes\":" << bytes << "}\n";
    }
    if (verify) print_sizes(runners, stats);
    if (mismatches) return fail(std::to_string(mismatches) + " mismatches");
    return 0;
}
