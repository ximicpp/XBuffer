// HFT demo, trading plan V6: a synthetic options market of OPRA's size and
// shape, and the message stream of one shard. Fixed seed: the same
// parameters give the same universe, the same streams and the same digests
// on every machine.
//
// The shape follows what OPRA publishes: about 1.6 million listed series
// (Databento, "Beyond 40 Gbps: processing OPRA in real time"); a peak of
// about 14 million messages a second in 10/2025, projected to 16-17 million
// in 2026-2027 (OPRA capacity projections, update 09/2025); over 200 billion
// quotes a day, about 8.5 million a second over a 6.5-hour session. Quotes
// are almost all of it, and they come in bursts: one tick of an underlying
// requotes its options near the money at once.
//
//   underlyings  `underlyings` (5,000), ranked; underlying r lists about
//                r^-size_exp of the contracts (0.7: the first about 37,000,
//                the last about 100) as expiries x strikes x {call, put}
//   ticks        underlying r ticks about r^-tick_exp times a second (0.6);
//                each tick requotes `breadth` (3%) of its contracts, drawn
//                by weight: near expiries and strikes near the money weigh
//                most, every contract a little (the sparse long tail). With
//                these exponents the 10 busiest underlyings send about 60%
//                of the messages
//   rate         `rate` messages a second for the whole market (8 million),
//                twice that in a burst from 0.8 s to 1.0 s of the window
//                (16 million: OPRA's projected peak)
//   books        the `book_share` (5%) most active contracts also have an
//                order book (order-level adds, cancels and executions,
//                `book_msgs` = 8% of the messages); each book keeps about
//                `depth` resting orders, 16 x sqrt(activity / the median
//                book's), 4 to 1,024, at most `max_book_orders` (2,048)
//   trades       `trade_msgs` (0.5%) of the messages are trades
//
// Shards: whole underlyings, assigned greedily by message rate (the busiest
// first, each to the shard with the least load so far). Contract ids are
// (underlying + 1) << 40 | expiry << 24 | strike << 1 | put; order ids
// (underlying + 1) << 32 | n, numbered per underlying, so an underlying's
// messages are the same whatever the shard map.
//
// A stream starts with the seed (one quote per contract and the resting
// orders of every book, as at the open), then the window in 1 ms periods,
// each sorted by time.
#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

#include "hft/v6_model.hpp"

namespace hft::v6 {

struct Params {
    std::uint64_t seed = 1;
    std::uint32_t contracts = 1'500'000;
    std::uint32_t underlyings = 5000;
    std::uint32_t shards = 8;
    double book_share = 0.05;
    double window_s = 2.0;
    double rate = 8.0e6;
    double burst_from_s = 0.8, burst_to_s = 1.0, burst_mult = 2.0;
    double size_exp = 0.7, tick_exp = 0.6, breadth = 0.03;
    double book_msgs = 0.08, trade_msgs = 0.005;
    std::uint32_t max_book_orders = 2048;
};

struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed = 0) : s(seed) {}
    std::uint64_t next() {  // splitmix64
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    double unit() { return double(next() >> 11) * 0x1.0p-53; }
    std::uint32_t below(std::uint32_t n) { return std::uint32_t((std::uint64_t(std::uint32_t(next())) * n) >> 32); }
    std::uint32_t poisson(double mean) {
        if (mean <= 0) return 0;
        if (mean > 40) {
            const double u1 = std::max(unit(), 1e-300), u2 = unit();
            const double z = std::sqrt(-2 * std::log(u1)) * std::cos(6.283185307179586 * u2);
            return std::uint32_t(std::max(0.0, std::round(mean + z * std::sqrt(mean))));
        }
        const double l = std::exp(-mean);
        double p = 1;
        std::uint32_t k = 0;
        do {
            ++k;
            p *= unit();
        } while (p > l);
        return k - 1;
    }
};

// Vose's alias method: draws index i with probability w[i] / sum(w).
struct Alias {
    std::vector<float> prob;
    std::vector<std::uint32_t> alias;
    void build(const std::vector<double>& w) {
        const std::size_t n = w.size();
        prob.assign(n, 1.0f);
        alias.resize(n);
        std::iota(alias.begin(), alias.end(), 0u);
        if (n == 0) return;
        const double sum = std::accumulate(w.begin(), w.end(), 0.0);
        std::vector<double> p(n);
        std::vector<std::uint32_t> small, large;
        for (std::size_t i = 0; i < n; ++i) {
            p[i] = w[i] * double(n) / sum;
            (p[i] < 1 ? small : large).push_back(std::uint32_t(i));
        }
        while (!small.empty() && !large.empty()) {
            const std::uint32_t s = small.back(), l = large.back();
            small.pop_back();
            prob[s] = float(p[s]);
            alias[s] = l;
            p[l] -= 1 - p[s];
            if (p[l] < 1) {
                large.pop_back();
                small.push_back(l);
            }
        }
    }
    std::uint32_t pick(Rng& r) const {
        const std::uint32_t i = r.below(std::uint32_t(prob.size()));
        return r.unit() < prob[i] ? i : alias[i];
    }
};

struct Chain {  // one underlying and its options
    std::uint32_t first = 0, size = 0;  // its contracts: Universe::contracts[first, first + size)
    std::uint32_t expiries = 0, strikes = 0;
    std::uint32_t shard = 0;
    std::uint32_t breadth = 1;  // contracts requoted per tick
    double ticks = 0;           // ticks a second
    double book_rate = 0;       // order book messages a second (all its books)
    double weight = 0;          // sum of its contracts' weights
    std::vector<std::uint32_t> books;  // Universe::books
};
struct Contract {
    std::uint64_t id = 0;
    std::uint32_t chain = 0;
    std::int32_t book = -1;  // Universe::books
    double weight = 0;
    double quote_rate = 0;  // quotes a second
    std::int32_t mid = 0;   // ticks of 0.01 at the open
};
struct BookSpec {
    std::uint32_t contract = 0;  // Universe::contracts (in a Stream: the quote slot)
    std::uint32_t depth = 0;     // resting orders it keeps, about
    std::uint32_t pool_reserve = 0;
    std::uint32_t level_reserve = 0;  // per side
    double rate = 0;  // messages a second
};

struct Universe {
    Params p;
    std::vector<Chain> chains;
    std::vector<Contract> contracts;
    std::vector<BookSpec> books;
    std::vector<std::vector<std::uint32_t>> shard_chains;
    std::vector<double> shard_rate;  // expected messages a second (outside the burst)
    double quote_trade = 0;          // probability that a requote also trades
};

inline Universe make_universe(const Params& p) {
    Universe u;
    u.p = p;
    const std::uint32_t U = p.underlyings;
    // Chain sizes: r^-size_exp, scaled so that the contracts add up to about p.contracts.
    std::vector<double> raw(U);
    for (std::uint32_t r = 0; r < U; ++r) raw[r] = std::pow(double(r + 1), -p.size_exp);
    double scale = double(p.contracts) / std::accumulate(raw.begin(), raw.end(), 0.0);
    u.chains.resize(U);
    for (int iter = 0; iter < 4; ++iter) {
        std::size_t total = 0;
        const double top = std::max(16.0, std::round(scale * raw[0]));
        for (std::uint32_t r = 0; r < U; ++r) {
            Chain& c = u.chains[r];
            const double want = std::max(16.0, std::round(scale * raw[r]));
            c.expiries = std::uint32_t(std::clamp(std::round(4 + 36 * std::sqrt(want / top)), 4.0, 40.0));
            c.strikes = std::max<std::uint32_t>(2, std::uint32_t(std::round(want / (2.0 * c.expiries))));
            c.size = 2 * c.expiries * c.strikes;
            total += c.size;
        }
        scale *= double(p.contracts) / double(total);
    }
    // Contracts, their weights and opening mids.
    for (std::uint32_t r = 0; r < U; ++r) {
        Chain& c = u.chains[r];
        c.first = std::uint32_t(u.contracts.size());
        const double tau = std::max(1.0, c.expiries / 4.0), sigma = std::max(1.0, c.strikes / 8.0);
        for (std::uint32_t e = 0; e < c.expiries; ++e)
            for (std::uint32_t k = 0; k < c.strikes; ++k)
                for (std::uint32_t put = 0; put < 2; ++put) {
                    Contract x;
                    x.id = std::uint64_t(r + 1) << 40 | std::uint64_t(e) << 24 | std::uint64_t(k) << 1 | put;
                    x.chain = r;
                    const double m = (double(k) - c.strikes / 2.0) / sigma;
                    x.weight = std::exp(-double(e) / tau) * std::exp(-0.5 * m * m) + 1e-3;
                    const double money = std::abs(double(k) - c.strikes / 2.0) / (c.strikes / 6.0 + 1);
                    x.mid = std::max(2, int(std::round(300 * std::sqrt((e + 1.0) / c.expiries) * std::exp(-money))));
                    c.weight += x.weight;
                    u.contracts.push_back(x);
                }
    }
    // Rates: quotes (and the trades they carry) are the rest after the book messages.
    const double quote_share = 1 - p.book_msgs - p.trade_msgs;
    u.quote_trade = p.trade_msgs / quote_share;
    double denom = 0;
    for (std::uint32_t r = 0; r < U; ++r) {
        Chain& c = u.chains[r];
        c.breadth = std::max<std::uint32_t>(1, std::uint32_t(std::round(p.breadth * c.size)));
        denom += std::pow(double(r + 1), -p.tick_exp) * c.breadth;
    }
    const double k_ticks = p.rate * quote_share / denom;
    for (std::uint32_t r = 0; r < U; ++r) {
        Chain& c = u.chains[r];
        c.ticks = k_ticks * std::pow(double(r + 1), -p.tick_exp);
        for (std::uint32_t i = c.first; i < c.first + c.size; ++i)
            u.contracts[i].quote_rate = c.ticks * c.breadth * u.contracts[i].weight / c.weight;
    }
    // Order books: the most active contracts.
    const std::size_t nb = std::size_t(std::round(p.book_share * double(u.contracts.size())));
    std::vector<std::uint32_t> order(u.contracts.size());
    std::iota(order.begin(), order.end(), 0u);
    std::nth_element(order.begin(), order.begin() + std::ptrdiff_t(nb), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        return u.contracts[a].quote_rate != u.contracts[b].quote_rate ? u.contracts[a].quote_rate > u.contracts[b].quote_rate : a < b;
    });
    order.resize(nb);
    std::sort(order.begin(), order.end());
    std::vector<double> rates;
    for (auto i : order) rates.push_back(u.contracts[i].quote_rate);
    std::nth_element(rates.begin(), rates.begin() + std::ptrdiff_t(rates.size() / 2), rates.end());
    const double median = rates.empty() ? 1 : rates[rates.size() / 2];
    double book_quote_sum = 0;
    for (auto i : order) book_quote_sum += u.contracts[i].quote_rate;
    const double beta = p.rate * p.book_msgs / book_quote_sum;
    const std::uint32_t max_depth = p.max_book_orders / 2;
    for (auto i : order) {
        BookSpec b;
        b.contract = i;
        b.depth = std::uint32_t(std::clamp(std::round(16 * std::sqrt(u.contracts[i].quote_rate / median)), 4.0, double(max_depth)));
        b.pool_reserve = std::min<std::uint32_t>(std::uint32_t(kMaxBookSlots), std::bit_ceil(std::max<std::uint32_t>(8, 2 * b.depth)));
        b.level_reserve = std::bit_ceil(std::clamp<std::uint32_t>(b.depth / 2, 8, 256));
        b.rate = beta * u.contracts[i].quote_rate;
        u.contracts[i].book = std::int32_t(u.books.size());
        Chain& c = u.chains[u.contracts[i].chain];
        c.books.push_back(std::uint32_t(u.books.size()));
        c.book_rate += b.rate;
        u.books.push_back(b);
    }
    // Shards: greedy by message rate.
    std::vector<std::uint32_t> by_load(U);
    std::iota(by_load.begin(), by_load.end(), 0u);
    auto load = [&](std::uint32_t r) { return u.chains[r].ticks * u.chains[r].breadth / quote_share * (1 - p.book_msgs) + u.chains[r].book_rate; };
    std::stable_sort(by_load.begin(), by_load.end(), [&](std::uint32_t a, std::uint32_t b) { return load(a) > load(b); });
    u.shard_rate.assign(p.shards, 0);
    u.shard_chains.assign(p.shards, {});
    for (auto r : by_load) {
        const auto s = std::uint32_t(std::min_element(u.shard_rate.begin(), u.shard_rate.end()) - u.shard_rate.begin());
        u.chains[r].shard = s;
        u.shard_rate[s] += load(r);
        u.shard_chains[s].push_back(r);
    }
    for (auto& v : u.shard_chains) std::sort(v.begin(), v.end());
    return u;
}

// One shard's state layout and messages.
struct Stream {
    std::uint32_t shard = 0;
    std::vector<std::uint64_t> contract_ids;  // quote slot -> contract id
    std::vector<std::int32_t> contract_book;  // quote slot -> book in the shard, -1
    std::vector<BookSpec> books;               // contract: the quote slot
    std::size_t order_reserve = 0;             // ids the order index is sized for (twice the books' depth)
    std::vector<Msg> msgs;
    std::size_t seed_end = 0;
    std::vector<std::size_t> period_begin;  // first message of each 1 ms period, and the end
    std::uint64_t digest = 0;
    std::size_t book_msgs = 0, trades = 0, peak_period = 0;
    std::vector<std::uint64_t> chain_msgs;  // messages of the window by chain (Universe::chains)

    std::size_t periods() const { return period_begin.size() - 1; }
    std::size_t window_msgs() const { return msgs.size() - seed_end; }
};

inline std::uint64_t digest_msg(std::uint64_t h, const Msg& m) {
    h = mix(mix(mix(h, m.contract), m.order_id), m.ts);
    h = mix(mix(h, std::uint64_t(m.px)), std::uint64_t(m.px2));
    return mix(mix(h, std::uint64_t(m.qty) << 32 | m.qty2), std::uint64_t(m.seq) << 32 | std::uint64_t(m.action) << 16 |
                                                               std::uint64_t(m.side) << 8 | m.flags);
}

// The stream of shard `shard` (all chains when the universe has one shard).
inline Stream make_stream(const Universe& u, std::uint32_t shard) {
    const Params& p = u.p;
    Stream st;
    st.shard = shard;
    const auto& chains = u.shard_chains[shard];
    // Layout: quote slots in chain order, books in chain order.
    std::vector<std::uint32_t> slot_of_contract_first(chains.size());
    std::vector<std::int32_t> local_book(u.books.size(), -1);
    for (std::size_t ci = 0; ci < chains.size(); ++ci) {
        const Chain& c = u.chains[chains[ci]];
        slot_of_contract_first[ci] = std::uint32_t(st.contract_ids.size());
        for (std::uint32_t i = c.first; i < c.first + c.size; ++i) {
            st.contract_ids.push_back(u.contracts[i].id);
            st.contract_book.push_back(-1);
        }
        for (auto b : c.books) {
            BookSpec bs = u.books[b];
            bs.contract = slot_of_contract_first[ci] + (bs.contract - c.first);
            local_book[b] = std::int32_t(st.books.size());
            st.contract_book[bs.contract] = std::int32_t(st.books.size());
            st.order_reserve += 2 * bs.depth;
            st.books.push_back(bs);
        }
    }
    // Generator state, per chain: its random numbers, its draws, its order numbers.
    struct Live {
        std::uint64_t id;
        std::int64_t px;
        std::uint32_t qty;
        std::uint8_t side;
    };
    struct Gen {
        Rng rng;
        Alias contract, book;
        std::uint64_t next_order = 1;
    };
    std::vector<Gen> gen(chains.size());
    std::vector<std::int32_t> mid(st.contract_ids.size());
    std::vector<std::vector<Live>> live(st.books.size());
    for (std::size_t ci = 0; ci < chains.size(); ++ci) {
        const Chain& c = u.chains[chains[ci]];
        gen[ci].rng = Rng(p.seed * 0x9e3779b97f4a7c15ull ^ (std::uint64_t(chains[ci]) + 1) * 0xd1b54a32d192ed03ull);
        std::vector<double> w(c.size);
        for (std::uint32_t i = 0; i < c.size; ++i) {
            w[i] = u.contracts[c.first + i].weight;
            mid[slot_of_contract_first[ci] + i] = u.contracts[c.first + i].mid;
        }
        gen[ci].contract.build(w);
        std::vector<double> bw;
        for (auto b : c.books) bw.push_back(u.books[b].rate);
        gen[ci].book.build(bw);
    }
    std::uint32_t seq = 0;
    std::vector<Msg> tmp;
    auto quote_msg = [&](std::uint32_t slot, std::uint64_t ts, Rng& r) {
        const std::int32_t m = mid[slot];
        const std::int32_t h = 1 + std::min(9, m / 200);
        Msg x{};
        x.contract = st.contract_ids[slot];
        x.ts = ts;
        x.px = std::int64_t(std::max(1, m - h)) * 100;
        x.px2 = std::int64_t(m + h) * 100;
        x.qty = 1 + r.below(500);
        x.qty2 = 1 + r.below(500);
        x.action = 'Q';
        return x;
    };
    // A book event: an add, or a cancel / execution / partial cancel of a resting order.
    auto book_event = [&](std::uint32_t lb, std::uint32_t ci, std::uint64_t ts, std::vector<Msg>& out) {
        Gen& g = gen[ci];
        Rng& r = g.rng;
        const BookSpec& bs = st.books[lb];
        auto& lv = live[lb];
        const std::int32_t m = mid[bs.contract];
        Msg x{};
        x.contract = st.contract_ids[bs.contract];
        x.ts = ts;
        const double p_add = lv.size() < bs.depth ? 0.6 : 0.4;
        if (lv.empty() || (lv.size() < p.max_book_orders && r.unit() < p_add)) {
            Live o;
            o.side = (r.next() & 1) ? 'B' : 'S';
            const int off = 1 + std::min(6, std::countr_zero(r.next() | (std::uint64_t(1) << 40)));
            o.px = std::int64_t(std::max(1, o.side == 'B' ? m - off : m + off)) * 100;
            o.qty = 1 + r.below(20);
            o.id = std::uint64_t(chains[ci] + 1) << 32 | g.next_order++;
            lv.push_back(o);
            x.action = 'A';
            x.order_id = o.id;
            x.px = o.px;
            x.qty = o.qty;
            x.side = o.side;
            out.push_back(x);
            return;
        }
        const double k = r.unit();
        const char act = k < 0.75 ? 'X' : k < 0.93 ? 'F' : 'C';
        // A cancel takes the farthest of 4 sampled orders from the mid, an
        // execution the nearest: books stay near the money.
        std::size_t pick = r.below(std::uint32_t(lv.size()));
        for (int t = 0; t < 3; ++t) {
            const std::size_t c2 = r.below(std::uint32_t(lv.size()));
            const auto d = [&](std::size_t i) { return std::abs(lv[i].px / 100 - m); };
            if (act == 'X' ? d(c2) > d(pick) : d(c2) < d(pick)) pick = c2;
        }
        Live& o = lv[pick];
        x.order_id = o.id;
        x.px = o.px;
        x.side = o.side;
        std::uint32_t q = o.qty;
        char a = act;
        if (a == 'F') q = 1 + r.below(o.qty);
        if (a == 'C') {
            if (o.qty <= 1) a = 'X';
            else q = 1 + r.below(o.qty - 1);
        }
        x.action = std::uint8_t(a);
        x.qty = q;
        if (q >= o.qty) {
            x.flags = kRemovesOrder;
            o = lv.back();
            lv.pop_back();
        } else {
            o.qty -= q;
        }
        out.push_back(x);
    };
    // Seed: one quote per contract, then each book's resting orders.
    for (std::size_t ci = 0; ci < chains.size(); ++ci) {
        const Chain& c = u.chains[chains[ci]];
        for (std::uint32_t i = 0; i < c.size; ++i) st.msgs.push_back(quote_msg(slot_of_contract_first[ci] + i, 0, gen[ci].rng));
    }
    for (std::size_t ci = 0; ci < chains.size(); ++ci) {
        const Chain& c = u.chains[chains[ci]];
        for (auto b : c.books) {
            const auto lb = std::uint32_t(local_book[b]);
            while (live[lb].size() < st.books[lb].depth) book_event(lb, std::uint32_t(ci), 0, st.msgs);
        }
    }
    for (auto& m : st.msgs) m.seq = ++seq;
    st.seed_end = st.msgs.size();
    // The window.
    const auto periods = std::size_t(std::llround(p.window_s * 1000));
    st.chain_msgs.assign(u.chains.size(), 0);
    st.period_begin.push_back(st.msgs.size());
    std::vector<std::uint32_t> who;  // chain of each message of tmp
    std::vector<std::uint64_t> times;
    for (std::size_t pi = 0; pi < periods; ++pi) {
        const std::uint64_t t0 = std::uint64_t(pi) * 1000000;
        const double s = double(pi) / 1000;
        const double mult = s >= p.burst_from_s && s < p.burst_to_s ? p.burst_mult : 1.0;
        tmp.clear();
        who.clear();
        for (std::size_t ci = 0; ci < chains.size(); ++ci) {
            const Chain& c = u.chains[chains[ci]];
            Gen& g = gen[ci];
            Rng& r = g.rng;
            const std::uint32_t ticks = r.poisson(c.ticks * mult * 1e-3);
            for (std::uint32_t t = 0; t < ticks; ++t) {
                const std::uint64_t ts = t0 + r.below(1000000);
                const int dir = (r.next() & 1) ? 1 : -1;
                for (std::uint32_t j = 0; j < c.breadth; ++j) {
                    const std::uint32_t slot = slot_of_contract_first[ci] + g.contract.pick(r);
                    if (r.unit() < 0.05) {
                        const int d = (st.contract_ids[slot] & 1) ? -dir : dir;
                        mid[slot] = std::max(2, mid[slot] + d);
                    }
                    const std::uint64_t at = std::min<std::uint64_t>(ts + 20 * j, t0 + 999999);
                    tmp.push_back(quote_msg(slot, at, r));
                    who.push_back(chains[ci]);
                    if (r.unit() < u.quote_trade) {
                        Msg x{};
                        x.contract = st.contract_ids[slot];
                        x.ts = at;
                        x.px = std::int64_t(mid[slot]) * 100;
                        x.qty = 1 + r.below(50);
                        x.action = 'T';
                        tmp.push_back(x);
                        who.push_back(chains[ci]);
                    }
                }
            }
            if (!c.books.empty()) {
                // In time order: an order's cancel must come after its add
                // (the period is sorted by time, stably).
                const std::uint32_t n = r.poisson(c.book_rate * mult * 1e-3);
                times.clear();
                for (std::uint32_t e = 0; e < n; ++e) times.push_back(t0 + r.below(1000000));
                std::sort(times.begin(), times.end());
                for (const std::uint64_t ts : times) {
                    const auto lb = std::uint32_t(local_book[c.books[g.book.pick(r)]]);
                    book_event(lb, std::uint32_t(ci), ts, tmp);
                    who.push_back(chains[ci]);
                }
            }
        }
        std::vector<std::uint32_t> idx(tmp.size());
        std::iota(idx.begin(), idx.end(), 0u);
        std::stable_sort(idx.begin(), idx.end(), [&](std::uint32_t a, std::uint32_t b) { return tmp[a].ts < tmp[b].ts; });
        for (auto i : idx) {
            Msg x = tmp[i];
            x.seq = ++seq;
            st.msgs.push_back(x);
            ++st.chain_msgs[who[i]];
            if (x.action == 'T') ++st.trades;
            else if (x.action != 'Q') ++st.book_msgs;
        }
        st.peak_period = std::max(st.peak_period, tmp.size());
        st.period_begin.push_back(st.msgs.size());
    }
    std::uint64_t h = 1469598103934665603ull;
    for (const Msg& m : st.msgs) h = digest_msg(h, m);
    st.digest = h;
    return st;
}

}  // namespace hft::v6
