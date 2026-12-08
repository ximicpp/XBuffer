// HFT demo, trading plan V6: the cases of v6_bench (see v6_bench.cpp).
#pragma once
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "hft/args.hpp"
#include "hft/case_replica.hpp"  // Zstd3, Pcts, must, ns_since
#include "hft/measure.hpp"
#include "hft/pretouch.hpp"
#include "hft/v6_gen.hpp"
#include "hft/v6_model.hpp"
#if __has_include(<zpp_bits.h>)
#include <zpp_bits.h>
#define HFT_V6_ZPP 1
#endif

#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace hft::v6 {

// ---- Memory of the process --------------------------------------------------------
// Resident size, its peak and the page tables (KiB). Linux: /proc/self/status;
// macOS: the task's resident size and its peak, no page table figure (-1).
struct Mem {
    long rss_kb = 0, hwm_kb = 0, pte_kb = -1;
    static Mem now() {
        Mem m;
#if defined(__linux__)
        if (FILE* f = std::fopen("/proc/self/status", "r")) {
            char line[256];
            while (std::fgets(line, sizeof line, f)) {
                long v = 0;
                if (std::sscanf(line, "VmRSS: %ld", &v) == 1) m.rss_kb = v;
                else if (std::sscanf(line, "VmHWM: %ld", &v) == 1) m.hwm_kb = v;
                else if (std::sscanf(line, "VmPTE: %ld", &v) == 1) m.pte_kb = v;
            }
            std::fclose(f);
        }
#elif defined(__APPLE__)
        mach_task_basic_info_data_t info{};
        mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
        if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
            m.rss_kb = long(info.resident_size / 1024);
            m.hwm_kb = long(info.resident_size_max / 1024);
        }
#endif
        return m;
    }
    std::string json() const {
        char b[128];
        std::snprintf(b, sizeof b, "{\"rss_kb\":%ld,\"hwm_kb\":%ld,\"pte_kb\":%ld}", rss_kb, hwm_kb, pte_kb);
        return b;
    }
};

// ---- Opening a shard: size it for the day, prefault, apply the seed ---------------
// The buffer's limit: one payload's 2 GiB, less 1 MiB; it grows on demand
// (VM storage: the payload never moves).
inline MaximumCapacity shard_capacity() {
    return maximum_capacity((std::size_t(2) << 30) - (std::size_t(1) << 20)).with_growth(XGrowPolicy::Automatic);
}

template <class S, class Ix>
void size_for_the_day(S& s, Ix& ix, const Stream& st, std::size_t pad_words = 0) {
    s.seq = 0;
    s.shard = st.shard;
    s.pad = 0;
    s.quotes.reserve(st.contract_ids.size());
    s.quotes.resize(st.contract_ids.size());
    for (std::size_t i = 0; i < st.contract_ids.size(); ++i) {
        Quote& q = s.quotes[i];
        q = Quote{};
        q.contract = st.contract_ids[i];
        q.book = st.contract_book[i];
    }
    s.books.reserve(st.books.size());
    for (const BookSpec& bs : st.books) {
        auto& b = s.books.emplace_back();
        b.instrument = bs.contract;
        b.free_head = -1;
        b.symbol = st.contract_ids[bs.contract];
        b.bids.reserve(bs.level_reserve);
        b.asks.reserve(bs.level_reserve);
        b.pool.reserve(bs.pool_reserve);
    }
    ix.reserve(s, st.contract_ids.size(), st.order_reserve);
    for (std::size_t i = 0; i < st.contract_ids.size(); ++i) ix.add_contract(s, st.contract_ids[i], std::uint32_t(i));
    if constexpr (requires { s.room; }) {
        if (pad_words) s.room.reserve(pad_words);
    }
}

// The bytes a shard sized for the day takes, about: create the buffer with
// it, so that its storage is what the reservations need (a buffer that grows
// into its reservations enables more than it uses, and prefault makes all of
// it resident).
inline std::size_t day_bytes(const Stream& st, std::size_t pad_words = 0) {
    auto table = [](std::size_t ids) {  // XIdIndex::reserve: bit_ceil(ids / 0.6) entries of 4 bytes
        return std::max<std::size_t>(16, std::bit_ceil((ids * 5 + 2) / 3)) * 4;
    };
    std::size_t n = 4096 + st.contract_ids.size() * sizeof(Quote) + table(st.contract_ids.size()) + table(st.order_reserve);
    n += st.books.size() * sizeof(XPoolBook);
    for (const BookSpec& b : st.books)
        n += std::size_t(b.pool_reserve) * sizeof(PoolOrder) + 2 * std::size_t(b.level_reserve) * sizeof(PoolLevel) + 3 * 16;
    return n + pad_words * sizeof(std::uint64_t);
}

inline std::size_t initial_bytes(const Args& a, const Stream& st, std::size_t pad_words = 0) {
    const double mb = a.num("--initial-mb", 0);
    return mb > 0 ? std::size_t(mb * double(std::size_t(1) << 20)) : day_bytes(st, pad_words) + day_bytes(st, pad_words) / 32;
}

struct Opened {
    double size_ns = 0, prefault_ns = 0, seed_ns = 0;
    long prefault_faults = 0;
};

// An XBuffer shard: created, sized, prefaulted, seeded.
inline Opened open_x(const Stream& st, XBuffer<XShard>& buf, Applier<XShard, XIx>& ap, std::size_t initial,
                     bool prefault = true, std::size_t pad_words = 0) {
    Opened o;
    auto t0 = std::chrono::steady_clock::now();
    buf = XBuffer<XShard>::create(initial, shard_capacity());
    if (!buf.edit([&](XShard& s) { size_for_the_day(s, ap.ix, st, pad_words); })) std::abort();
    o.size_ns = ns_since(t0);
    if (prefault) {
        const PretouchResult r = pretouch(buf);
        o.prefault_ns = r.ns;
        o.prefault_faults = r.faults;
    }
    t0 = std::chrono::steady_clock::now();
    if (!buf.edit([&](XShard& s) {
            ap.begin(s);
            for (std::size_t i = 0; i < st.seed_end; ++i) ap.apply(s, st.msgs[i]);
        }))
        std::abort();
    o.seed_ns = ns_since(t0);
    return o;
}

inline Opened open_std(const Stream& st, StdShard& s, Applier<StdShard, StdIx>& ap) {
    Opened o;
    auto t0 = std::chrono::steady_clock::now();
    size_for_the_day(s, ap.ix, st);
    o.size_ns = ns_since(t0);
    t0 = std::chrono::steady_clock::now();
    ap.begin(s);
    for (std::size_t i = 0; i < st.seed_end; ++i) ap.apply(s, st.msgs[i]);
    o.seed_ns = ns_since(t0);
    return o;
}

// Periods [from, to) of the window: f(first message, end).
template <class F>
void for_periods(const Stream& st, std::size_t from, std::size_t to, F&& f) {
    for (std::size_t p = from; p < to; ++p) f(st.period_begin[p], st.period_begin[p + 1]);
}

inline std::size_t period_limit(const Args& a, const Stream& st) {
    const auto n = std::size_t(a.num("--periods", 0));
    return n && n < st.periods() ? n : st.periods();
}

inline Params params_from(const Args& a) {
    Params p;
    p.seed = std::uint64_t(a.num("--seed", 1));
    p.contracts = std::uint32_t(a.num("--contracts", p.contracts));
    p.underlyings = std::uint32_t(a.num("--underlyings", p.underlyings));
    p.shards = std::uint32_t(a.num("--shards", p.shards));
    p.book_share = a.num("--book-share", p.book_share);
    p.window_s = a.num("--window-s", p.window_s);
    p.rate = a.num("--rate", p.rate);
    return p;
}

inline std::string shard_tag(const Params& p, std::uint32_t shard) {
    char b[96];
    std::snprintf(b, sizeof b, "\"contracts_total\":%u,\"shards\":%u,\"shard\":%u,\"window_s\":%g,\"rate\":%.0f", p.contracts,
                  p.shards, shard, p.window_s, p.rate);
    return b;
}

// ---- universe: the market, each shard's layout and stream --------------------------
inline int run_universe(const Args& a) {
    const Params p = params_from(a);
    const Universe u = make_universe(p);
    std::vector<std::uint64_t> chain_msgs(u.chains.size(), 0);
    std::size_t total_msgs = 0, total_seed = 0, total_orders = 0, total_depth = 0;
    for (std::uint32_t s = 0; s < p.shards; ++s) {
        const Stream st = make_stream(u, s);
        for (std::size_t c = 0; c < chain_msgs.size(); ++c) chain_msgs[c] += st.chain_msgs[c];
        std::size_t depth = 0, pool_res = 0, level_res = 0;
        for (const auto& b : st.books) {
            depth += b.depth;
            pool_res += b.pool_reserve;
            level_res += b.level_reserve;
        }
        std::size_t burst_msgs = 0;
        for (std::size_t pi = 0; pi < st.periods(); ++pi) {
            const double t = double(pi) / 1000;
            if (t >= p.burst_from_s && t < p.burst_to_s) burst_msgs += st.period_begin[pi + 1] - st.period_begin[pi];
        }
        total_msgs += st.window_msgs();
        total_seed += st.seed_end;
        total_orders += st.order_reserve;
        total_depth += depth;
        std::printf("{\"case\":\"v6_universe\",%s,\"underlyings\":%zu,\"contracts\":%zu,\"books\":%zu,\"depth\":%zu,"
                    "\"pool_reserve\":%zu,\"level_reserve\":%zu,\"order_reserve\":%zu,\"seed_msgs\":%zu,\"window_msgs\":%zu,"
                    "\"book_msgs\":%zu,\"trades\":%zu,\"periods\":%zu,\"peak_period_msgs\":%zu,\"burst_msgs\":%zu,"
                    "\"expected_rate\":%.0f,\"stream_digest\":\"%016llx\"}\n",
                    shard_tag(p, s).c_str(), u.shard_chains[s].size(), st.contract_ids.size(), st.books.size(), depth,
                    pool_res, level_res, st.order_reserve, st.seed_end, st.window_msgs(), st.book_msgs, st.trades,
                    st.periods(), st.peak_period, burst_msgs, u.shard_rate[s], (unsigned long long)st.digest);
        std::fflush(stdout);
    }
    std::vector<std::uint64_t> sorted = chain_msgs;
    std::sort(sorted.begin(), sorted.end(), std::greater<>());
    std::uint64_t top1 = 0, top10 = 0, top100 = 0;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (i < 1) top1 += sorted[i];
        if (i < 10) top10 += sorted[i];
        if (i < 100) top100 += sorted[i];
    }
    // Contracts that got no message in the window (the sparse long tail).
    std::size_t biggest_chain = 0;
    for (const auto& c : u.chains) biggest_chain = std::max<std::size_t>(biggest_chain, c.size);
    std::printf("{\"case\":\"v6_market\",\"contracts\":%zu,\"underlyings\":%zu,\"books\":%zu,\"biggest_chain\":%zu,"
                "\"seed_msgs\":%zu,\"window_msgs\":%zu,\"msgs_per_s\":%.0f,\"depth\":%zu,\"order_reserve\":%zu,"
                "\"top1_share\":%.4f,\"top10_share\":%.4f,\"top100_share\":%.4f}\n",
                u.contracts.size(), u.chains.size(), u.books.size(), biggest_chain, total_seed, total_msgs,
                double(total_msgs) / p.window_s, total_depth, total_orders, double(top1) / double(total_msgs),
                double(top10) / double(total_msgs), double(top100) / double(total_msgs));
    return 0;
}

// ---- replay: the replica keeps up (Ir per message: xo against the hand-written pool) ----
inline int run_replay(const Args& a) {
    const Params p = params_from(a);
    const auto shard = std::uint32_t(a.num("--shard", 0));
    const std::string form = a.get("--form", "xo");
    const std::string ir = a.get("--ir", "apply");
    const Universe u = make_universe(p);
    const Stream st = make_stream(u, shard);
    const std::size_t np = period_limit(a, st);
    Region win{"apply", &ir};
    Pcts period;
    std::uint64_t dg = 0, growths = 0;
    std::size_t msgs = st.period_begin[np] - st.seed_end, bytes = 0;
    Opened o;
    const Mem m0 = Mem::now();
    Mem m1, m2;
    if (form == "xo") {
        XBuffer<XShard> buf;
        Applier<XShard, XIx> ap;
        o = open_x(st, buf, ap, initial_bytes(a, st));
        m1 = Mem::now();
        for_periods(st, 0, np, [&](std::size_t b, std::size_t e) {
            const auto t0 = std::chrono::steady_clock::now();
            bool ok = false;
            win.time([&] {
                ok = buf.edit([&](XShard& s) {
                    ap.begin(s);
                    for (std::size_t i = b; i < e; ++i) ap.apply(s, st.msgs[i]);
                });
            });
            if (!ok) std::abort();
            period.add(ns_since(t0));
        });
        m2 = Mem::now();
        buf.read([&](const XShard& s) { dg = digest(s); });
        growths = ap.growths;
        bytes = buf.get_size();
    } else if (form == "pool") {
        StdShard s;
        Applier<StdShard, StdIx> ap;
        o = open_std(st, s, ap);
        m1 = Mem::now();
        for_periods(st, 0, np, [&](std::size_t b, std::size_t e) {
            const auto t0 = std::chrono::steady_clock::now();
            win.time([&] {
                ap.begin(s);
                for (std::size_t i = b; i < e; ++i) ap.apply(s, st.msgs[i]);
            });
            period.add(ns_since(t0));
        });
        m2 = Mem::now();
        dg = digest(s);
        growths = ap.growths;
        bytes = ap.ix.contracts.bytes() + ap.ix.orders.bytes();  // the indexes outside the state
    } else {
        std::fprintf(stderr, "unknown form %s\n", form.c_str());
        return 2;
    }
    double total = 0;
    for (double v : period.v) total += v;
    std::printf("{\"case\":\"v6_replay\",%s,\"form\":\"%s\",\"periods\":%zu,\"msgs\":%zu,\"ns_per_msg\":%.2f,"
                "\"busy\":%.4f,\"period_ns\":%s,\"growths\":%llu,\"bytes\":%zu,\"size_ns\":%.0f,"
                "\"prefault_ns\":%.0f,\"seed_ns\":%.0f,\"mem_start\":%s,\"mem_open\":%s,\"mem_end\":%s,\"digest\":\"%016llx\"}\n",
                shard_tag(p, shard).c_str(), form.c_str(), np, msgs, msgs ? total / double(msgs) : 0.0,
                total / (double(np) * 1e6), period.json().c_str(), (unsigned long long)growths, bytes, o.size_ns,
                o.prefault_ns, o.seed_ns, m0.json().c_str(), m1.json().c_str(), m2.json().c_str(), (unsigned long long)dg);
    return 0;
}

// ---- snapshot: bytes, and snapshot to ready (xo against zpp_bits) ------------------
// The state at --at (default half) of the window. Repetition 0 receives into
// fresh memory (cold); the others into a target sized and prefaulted before
// (xo: a buffer created with the state's size and prefaulted; zpp: the
// objects of repetition 0, which hold the capacity). Ready: the receiver can
// find a contract by its id and read its quote. For zpp that takes a rebuild
// of the contract index; the order index (needed to apply book messages) is
// rebuilt after it and reported apart.
inline int run_snapshot(const Args& a) {
    const Params p = params_from(a);
    const auto shard = std::uint32_t(a.num("--shard", 0));
    const std::string format = a.get("--format", "xo");
    const std::string ir = a.get("--ir", "ready");
    const int repeat = std::max(2, int(a.num("--repeat", 11)));
    const Universe u = make_universe(p);
    const Stream st = make_stream(u, shard);
    const std::size_t at = std::size_t(double(st.periods()) * a.num("--at", 0.5));
    const std::uint64_t probe_id = st.contract_ids[st.contract_ids.size() / 2];
    Zstd3 z;
    std::vector<double> snap_ns, ready_ns, orders_ns;
    std::size_t bytes = 0, zbytes = 0, bytes_slack0 = 0, zbytes_slack0 = 0, state_bytes = 0;
    std::uint64_t ds = 0, dc = 0;
    std::int64_t probe_px = 0, probe_px_server = 0;
    Region r_snap_cold{"snapshot_cold", &ir}, r_ready_cold{"ready_cold", &ir};
    if (format == "xo") {
        XBuffer<XShard> server;
        Applier<XShard, XIx> ap;
        open_x(st, server, ap, initial_bytes(a, st));
        if (!server.edit([&](XShard& s) {
                ap.begin(s);
                for (std::size_t i = st.seed_end; i < st.period_begin[at]; ++i) ap.apply(s, st.msgs[i]);
            }))
            std::abort();
        server.read([&](const XShard& s) {
            ds = digest(s);
            probe_px_server = s.quotes[s.contracts.find(probe_id, XIx::quote_key(s))].bid_px;
        });
        state_bytes = server.get_size();
        std::string wire;
        XReceiver<XLink::from_server> rx(shard_capacity());
        XBuffer<XShard> client;  // repetition 0: no storage, fresh memory
        std::optional<XBuffer<XShard>> target;
        for (int r = 0; r < repeat; ++r) {
            if (r == 1) {
                // The prefaulted target, made before the snapshot (not timed).
                target.emplace(XBuffer<XShard>::create(state_bytes + (std::size_t(1) << 20), shard_capacity()));
                (void)pretouch(*target);
            }
            XBuffer<XShard>& c = r == 0 ? client : *target;
            Region rs{r == 0 ? "snapshot_cold" : "snapshot", &ir}, rr{r == 0 ? "ready_cold" : "ready", &ir};
            rs.time([&] { server.save_compact_into(wire); });
            rr.time([&] {
                if (!rx.reload(c, wire)) std::abort();
                c.read([&](const XShard& s) { probe_px = s.quotes[s.contracts.find(probe_id, XIx::quote_key(s))].bid_px; });
            });
            snap_ns.push_back(rs.ns);
            ready_ns.push_back(rr.ns);
            orders_ns.push_back(0);
            if (r == 0) {
                bytes = wire.size();
                zbytes = z.size(wire.data(), wire.size());
            }
        }
        target->read([&](const XShard& s) { dc = digest(s); });
        std::string w0;
        XCompactOptions o0;
        o0.slack_div = 0;
        server.save_compact_into(w0, o0);
        bytes_slack0 = w0.size();
        zbytes_slack0 = z.size(w0.data(), w0.size());
#if HFT_V6_ZPP
    } else if (format == "zpp") {
        StdShard server;
        Applier<StdShard, StdIx> ap;
        open_std(st, server, ap);
        ap.begin(server);
        for (std::size_t i = st.seed_end; i < st.period_begin[at]; ++i) ap.apply(server, st.msgs[i]);
        ds = digest(server);
        probe_px_server = server.quotes[ap.ix.quote(server, probe_id)].bid_px;
        std::vector<std::byte> wire;
        StdShard client;
        StdIx cix;  // sized as the server's (its capacity kept between repetitions)
        for (int r = 0; r < repeat; ++r) {
            if (r == 0) cix.reserve(client, ap.ix.reserved_contracts, ap.ix.reserved_orders);
            Region rs{r == 0 ? "snapshot_cold" : "snapshot", &ir}, rr{r == 0 ? "ready_cold" : "ready", &ir},
                ro{r == 0 ? "orders_cold" : "orders", &ir};
            rs.time([&] {
                wire.clear();
                zpp::bits::out out(wire);
                if (zpp::bits::failure(out(server))) std::abort();
            });
            rr.time([&] {
                zpp::bits::in in{std::span<const std::byte>(wire)};
                if (zpp::bits::failure(in(client))) std::abort();
                cix.rebuild_contracts(client);
                probe_px = client.quotes[cix.quote(client, probe_id)].bid_px;
            });
            ro.time([&] { cix.rebuild_orders(client); });
            snap_ns.push_back(rs.ns);
            ready_ns.push_back(rr.ns);
            orders_ns.push_back(ro.ns);
            if (r == 0) {
                bytes = wire.size();
                zbytes = z.size(wire.data(), wire.size());
            }
        }
        dc = digest(client);
        state_bytes = bytes;
        bytes_slack0 = bytes;
        zbytes_slack0 = zbytes;
#endif
    } else {
        std::fprintf(stderr, "unknown format %s\n", format.c_str());
        return 2;
    }
    const std::vector<double> ws(snap_ns.begin() + 1, snap_ns.end()), wr(ready_ns.begin() + 1, ready_ns.end()),
        wo(orders_ns.begin() + 1, orders_ns.end());
    std::printf("{\"case\":\"v6_snapshot\",%s,\"format\":\"%s\",\"at_period\":%zu,\"state_bytes\":%zu,\"bytes\":%zu,"
                "\"zstd\":%zu,\"bytes_slack0\":%zu,\"zstd_slack0\":%zu,\"repeat\":%d,\"snapshot_cold_ns\":%.0f,"
                "\"ready_cold_ns\":%.0f,\"orders_cold_ns\":%.0f,\"snapshot_p50_ns\":%.0f,\"ready_p50_ns\":%.0f,"
                "\"ready_p99_ns\":%.0f,\"orders_p50_ns\":%.0f,\"probe_ok\":%s,\"digest\":\"%016llx\",\"client_digest\":\"%016llx\"}\n",
                shard_tag(p, shard).c_str(), format.c_str(), at, state_bytes, bytes, zbytes, bytes_slack0, zbytes_slack0,
                repeat, snap_ns[0], ready_ns[0], orders_ns[0], sample_quantile(ws, 0.5), sample_quantile(wr, 0.5),
                sample_quantile(wr, 0.99), sample_quantile(wo, 0.5), probe_px == probe_px_server ? "true" : "false",
                (unsigned long long)ds, (unsigned long long)dc);
    return ds == dc && probe_px == probe_px_server ? 0 : 1;
}

// ---- delta: touched_only deltas from the replica to a reader -----------------------
// The replica applies each 1 ms period with touches, then writes one
// touched_only delta; the reader applies it. --record copy (the baseline
// keeps a copy of the payload) or touches (no copy). --pad-mb N reserves N
// MiB more in the buffer, unused: the same deltas from a larger buffer.
// --seq-touch msg (default: the shard's sequence number touched by every
// message, as xpool.hpp does) or period (once, after the period's
// messages). After the key delta one touched_only delta with nothing
// changed is written and applied before the window: a baseline's first
// touched_only delta from a buffer compares everything (reported apart).
inline int run_delta(const Args& a) {
    const Params p = params_from(a);
    const auto shard = std::uint32_t(a.num("--shard", 0));
    const std::string ir = a.get("--ir", "encode");
    const std::string record_name = a.get("--record", "copy");
    const XDeltaRecord record = record_name == "touches" ? XDeltaRecord::touches : XDeltaRecord::copy;
    const auto pad_mb = std::size_t(a.num("--pad-mb", 0));
    const std::string seq_touch = a.get("--seq-touch", "msg");
    const Universe u = make_universe(p);
    const Stream st = make_stream(u, shard);
    const std::size_t np = period_limit(a, st);
    XBuffer<XShard> rep;
    Applier<XShard, XIx> ap;
    ap.touch_seq = seq_touch != "period";
    const std::size_t pad_words = pad_mb * (std::size_t(1) << 20) / sizeof(std::uint64_t);
    open_x(st, rep, ap, initial_bytes(a, st, pad_words), true, pad_words);
    const Mem m_open = Mem::now();
    XReceiver<XLink::server_peer> rx(shard_capacity());
    XBuffer<XShard> reader;
    XDeltaCursor cursor;
    XDeltaBaseline base{record};
    std::string d;
    Zstd3 z;
    auto t0 = std::chrono::steady_clock::now();
    rep.save_delta_into(d, base);
    const double key_ns = ns_since(t0);
    const std::size_t key_bytes = d.size(), key_zstd = z.size(d.data(), d.size());
    must(rx.apply_delta(reader, d, cursor), "key delta");
    XDeltaOptions opt;
    opt.touched_only = true;
    t0 = std::chrono::steady_clock::now();
    const XDeltaStats first = rep.save_delta_into(d, base, opt);
    const double first_ns = ns_since(t0);
    if (!d.empty()) must(rx.apply_delta(reader, d, cursor), "first touched_only delta");
    const Mem m_key = Mem::now();
    Region r_apply{"apply_touch", &ir}, r_enc{"encode", &ir}, r_read{"reader", &ir};
    Pcts apply_ns, enc_ns, read_ns, dbytes, blocks, compared;
    std::uint64_t total = 0, ztotal = 0, msgs = 0;
    for_periods(st, 0, np, [&](std::size_t b, std::size_t e) {
        bool ok = false;
        auto t1 = std::chrono::steady_clock::now();
        r_apply.time([&] {
            ok = rep.edit([&](XShard& s) {
                const BufTouch<XBuffer<XShard>> touch{&rep};
                ap.begin(s);
                for (std::size_t i = b; i < e; ++i) ap.apply(s, st.msgs[i], touch);
                if (!ap.touch_seq) touch.bytes(&s.seq, sizeof s.seq);
            });
        });
        if (!ok) std::abort();
        apply_ns.add(ns_since(t1));
        XDeltaStats ds{};
        t1 = std::chrono::steady_clock::now();
        r_enc.time([&] { ds = rep.save_delta_into(d, base, opt); });
        enc_ns.add(ns_since(t1));
        t1 = std::chrono::steady_clock::now();
        r_read.time([&] {
            if (!d.empty()) must(rx.apply_delta(reader, d, cursor), "delta");
        });
        read_ns.add(ns_since(t1));
        dbytes.add(double(d.size()));
        blocks.add(double(ds.blocks));
        compared.add(double(ds.compared_bytes));
        total += d.size();
        ztotal += z.size(d.data(), d.size());
        msgs += e - b;
    });
    std::uint64_t dr = 0, dd = 0;
    rep.read([&](const XShard& s) { dr = digest(s); });
    reader.read([&](const XShard& s) { dd = digest(s); });
    const Mem m_end = Mem::now();
    std::printf("{\"case\":\"v6_delta\",%s,\"record\":\"%s\",\"seq_touch\":\"%s\",\"first_compared_bytes\":%llu,"
                "\"first_ns\":%.0f,\"pad_mb\":%zu,\"buffer_bytes\":%zu,\"periods\":%zu,\"msgs\":%llu,"
                "\"key_bytes\":%zu,\"key_zstd\":%zu,\"key_ns\":%.0f,\"delta_bytes\":%llu,\"delta_zstd\":%llu,"
                "\"apply_touch_ns\":%s,\"encode_ns\":%s,\"reader_ns\":%s,\"delta_size\":%s,\"blocks\":%s,\"compared_bytes\":%s,"
                "\"mem_open\":%s,\"mem_key\":%s,\"mem_end\":%s,\"digest\":\"%016llx\",\"reader_digest\":\"%016llx\"}\n",
                shard_tag(p, shard).c_str(), record_name.c_str(), seq_touch.c_str(),
                (unsigned long long)first.compared_bytes, first_ns, pad_mb, rep.get_size(), np, (unsigned long long)msgs,
                key_bytes, key_zstd, key_ns, (unsigned long long)total, (unsigned long long)ztotal, apply_ns.json().c_str(),
                enc_ns.json().c_str(), read_ns.json().c_str(), dbytes.json().c_str(), blocks.json().c_str(),
                compared.json().c_str(), m_open.json().c_str(), m_key.json().c_str(), m_end.json().c_str(),
                (unsigned long long)dr, (unsigned long long)dd);
    return dr == dd ? 0 : 1;
}

// ---- rss: every shard in one process --------------------------------------------
// Each shard is sized for the day and prefaulted, then seeded, then runs
// its window; its stream is freed before the next shard. Resident size
// after each step; the last line has the totals.
inline int run_rss(const Args& a) {
    const Params p = params_from(a);
    const bool prefault = a.num("--prefault", 1) != 0;
    const Universe u = make_universe(p);
    std::vector<XBuffer<XShard>> bufs(p.shards);
    std::size_t total_size = 0, total_reserved = 0;
    std::uint64_t growths = 0;
    const Mem m0 = Mem::now();
    for (std::uint32_t s = 0; s < p.shards; ++s) {
        std::optional<Stream> st(make_stream(u, s));
        const Mem before = Mem::now();
        Applier<XShard, XIx> ap;
        auto t0 = std::chrono::steady_clock::now();
        bufs[s] = XBuffer<XShard>::create(initial_bytes(a, *st), shard_capacity());
        if (!bufs[s].edit([&](XShard& x) { size_for_the_day(x, ap.ix, *st); })) std::abort();
        const double size_ns = ns_since(t0);
        PretouchResult pt;
        if (prefault) pt = pretouch(bufs[s]);
        const Mem sized = Mem::now();
        const std::size_t size_open = bufs[s].get_size();
        if (!bufs[s].edit([&](XShard& x) {
                ap.begin(x);
                for (std::size_t i = 0; i < st->seed_end; ++i) ap.apply(x, st->msgs[i]);
            }))
            std::abort();
        const Mem seeded = Mem::now();
        const long f0 = Usage::now().minflt;
        for_periods(*st, 0, st->periods(), [&](std::size_t b, std::size_t e) {
            if (!bufs[s].edit([&](XShard& x) {
                    ap.begin(x);
                    for (std::size_t i = b; i < e; ++i) ap.apply(x, st->msgs[i]);
                }))
                std::abort();
        });
        const long window_faults = Usage::now().minflt - f0;
        const Mem ran = Mem::now();
        const std::size_t stream_bytes = st->msgs.capacity() * sizeof(Msg);
        st.reset();
        const Mem freed = Mem::now();
        total_size += bufs[s].get_size();
        total_reserved += bufs[s].reserved_bytes();
        growths += ap.growths;
        std::printf("{\"case\":\"v6_rss\",%s,\"prefault\":%s,\"buffer_bytes_open\":%zu,\"buffer_bytes\":%zu,"
                    "\"reserved_bytes\":%zu,\"accessible_bytes\":%zu,\"size_ns\":%.0f,\"prefault_ns\":%.0f,\"prefault_faults\":%ld,"
                    "\"window_faults\":%ld,\"growths\":%llu,\"stream_bytes\":%zu,\"mem_before\":%s,\"mem_sized\":%s,"
                    "\"mem_seeded\":%s,\"mem_ran\":%s,\"mem_freed\":%s}\n",
                    shard_tag(p, s).c_str(), prefault ? "true" : "false", size_open, bufs[s].get_size(),
                    bufs[s].reserved_bytes(), bufs[s].accessible_bytes(), size_ns, pt.ns, pt.faults, window_faults,
                    (unsigned long long)ap.growths, stream_bytes, before.json().c_str(), sized.json().c_str(),
                    seeded.json().c_str(), ran.json().c_str(), freed.json().c_str());
        std::fflush(stdout);
    }
    const Mem m1 = Mem::now();
    std::printf("{\"case\":\"v6_rss_total\",\"contracts_total\":%u,\"shards\":%u,\"prefault\":%s,\"buffer_bytes\":%zu,"
                "\"reserved_bytes\":%zu,\"growths\":%llu,\"mem_start\":%s,\"mem_end\":%s}\n",
                p.contracts, p.shards, prefault ? "true" : "false", total_size, total_reserved, (unsigned long long)growths,
                m0.json().c_str(), m1.json().c_str());
    return 0;
}

// ---- clone: a GB-scale snapshot stall --------------------------------------------
// The replica runs to --at of the window, then takes the snapshot by
// --mode, then runs --after periods (default 500) more:
//   none        nothing (the baseline for the periods after)
//   save        save_compact_into on the replica itself (the replica stalls for the encode)
//   clone       clone(): a new buffer; the snapshot would be encoded from it on another thread
//   clone_into  clone_into a standby buffer created and prefaulted before the open
//   fork        fork(): the child encodes (save_compact_into) and exits; the replica
//               goes on, and pays a copy-on-write fault for each page it writes
//               first while the child lives
// Reported: the stall, its page faults, and the periods after (time and
// faults, split at the child's exit for fork).
inline int run_clone(const Args& a) {
    const Params p = params_from(a);
    const auto shard = std::uint32_t(a.num("--shard", 0));
    const std::string mode = a.get("--mode", "clone");
    const Universe u = make_universe(p);
    const Stream st = make_stream(u, shard);
    const std::size_t at = std::size_t(double(st.periods()) * a.num("--at", 0.25));
    const std::size_t after = std::min(st.periods() - at, std::size_t(a.num("--after", 500)));
    XBuffer<XShard> rep;
    Applier<XShard, XIx> ap;
    const std::size_t pad_words = std::size_t(a.num("--pad-mb", 0)) * (std::size_t(1) << 20) / sizeof(std::uint64_t);
    open_x(st, rep, ap, initial_bytes(a, st, pad_words), true, pad_words);
    auto run = [&](std::size_t from, std::size_t to, Pcts* t, long* faults) {
        for_periods(st, from, to, [&](std::size_t b, std::size_t e) {
            const long f0 = Usage::now().minflt;
            const auto t0 = std::chrono::steady_clock::now();
            if (!rep.edit([&](XShard& s) {
                    ap.begin(s);
                    for (std::size_t i = b; i < e; ++i) ap.apply(s, st.msgs[i]);
                }))
                std::abort();
            if (t) t->add(ns_since(t0));
            if (faults) *faults += Usage::now().minflt - f0;
        });
    };
    run(0, at, nullptr, nullptr);
    std::optional<XBuffer<XShard>> standby;
    PretouchResult pt;
    if (mode == "clone_into") {
        standby.emplace(XBuffer<XShard>::create(rep.get_size() + (std::size_t(1) << 20), shard_capacity()));
        pt = pretouch(*standby);
    }
    std::uint64_t d_at = 0;  // the state the snapshot holds
    rep.read([&](const XShard& s) { d_at = digest(s); });
    const Mem m_before = Mem::now();
    const std::size_t state_bytes = rep.get_size();
    double stall_ns = 0, child_ns = 0;
    long stall_faults = 0;
    std::size_t snap_bytes = 0;
    int pipefd[2] = {-1, -1};
    pid_t child = -1;
    std::optional<XBuffer<XShard>> copy;
    std::string wire;
    const long f0 = Usage::now().minflt;
    const auto t0 = std::chrono::steady_clock::now();
    if (mode == "save") {
        rep.save_compact_into(wire);
        snap_bytes = wire.size();
    } else if (mode == "clone") {
        copy.emplace(rep.clone());
    } else if (mode == "clone_into") {
        rep.clone_into(*standby);
    } else if (mode == "fork") {
        if (::pipe(pipefd) != 0) std::abort();
        child = ::fork();
        if (child == 0) {
            const auto c0 = std::chrono::steady_clock::now();
            std::string w;
            rep.save_compact_into(w);
            const double ns[2] = {ns_since(c0), double(w.size())};
            if (::write(pipefd[1], ns, sizeof ns) != sizeof ns) _exit(1);
            _exit(0);
        }
        if (child < 0) std::abort();
    } else if (mode != "none") {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    stall_ns = ns_since(t0);
    stall_faults = Usage::now().minflt - f0;
    const Mem m_after = Mem::now();
    // The periods after; for fork, split at the child's exit.
    Pcts during, post;
    long faults_during = 0, faults_post = 0;
    std::size_t periods_during = 0;
    bool alive = child > 0;
    for (std::size_t q = at; q < at + after; ++q) {
        if (alive) {
            int status = 0;
            if (::waitpid(child, &status, WNOHANG) == child) alive = false;
        }
        if (alive) {
            run(q, q + 1, &during, &faults_during);
            ++periods_during;
        } else {
            run(q, q + 1, &post, &faults_post);
        }
    }
    if (alive) ::waitpid(child, nullptr, 0);
    if (child > 0) {
        double ns[2] = {0, 0};
        if (::read(pipefd[0], ns, sizeof ns) == sizeof ns) {
            child_ns = ns[0];
            snap_bytes = std::size_t(ns[1]);
        }
        ::close(pipefd[0]);
        ::close(pipefd[1]);
    }
    std::uint64_t dcopy = 0;
    if (copy) copy->read([&](const XShard& s) { dcopy = digest(s); });
    if (standby) standby->read([&](const XShard& s) { dcopy = digest(s); });
    std::printf("{\"case\":\"v6_clone\",%s,\"mode\":\"%s\",\"at_period\":%zu,\"after\":%zu,\"state_bytes\":%zu,"
                "\"page_bytes\":%ld,\"stall_ns\":%.0f,\"stall_faults\":%ld,\"standby_prefault_ns\":%.0f,"
                "\"snapshot_bytes\":%zu,\"child_ns\":%.0f,\"periods_during\":%zu,\"during_ns\":%s,\"faults_during\":%ld,"
                "\"post_ns\":%s,\"faults_post\":%ld,\"mem_before\":%s,\"mem_after\":%s,\"digest_at\":\"%016llx\",\"copy_digest\":\"%016llx\"}\n",
                shard_tag(p, shard).c_str(), mode.c_str(), at, after, state_bytes, long(::sysconf(_SC_PAGESIZE)), stall_ns,
                stall_faults, pt.ns, snap_bytes, child_ns, periods_during, during.json().c_str(), faults_during,
                post.json().c_str(), faults_post, m_before.json().c_str(), m_after.json().c_str(), (unsigned long long)d_at,
                (unsigned long long)dcopy);
    return (copy || standby) && dcopy != d_at ? 1 : 0;
}

}  // namespace hft::v6
