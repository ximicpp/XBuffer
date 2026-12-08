// HFT demo, trading plan V6: an options market of OPRA's size (about 1.5
// million contracts) in shards. The records, the shard state in an XBuffer
// and as the hand-written pool, and one apply routine for both.
//
// A shard holds the quote table of its contracts and the order books of its
// most active ones:
//
//   quotes     a slot pool of Quote records (64 bytes: the contract's best bid
//              and ask, last trade, volume, sequence), one per listed contract
//   contracts  contract id -> quote slot (XIdIndex; a probe reads the id from
//              the quote record)
//   books      the order books, in the layout of xo_pool_x19 (xpool.hpp): per
//              book price levels in sorted arrays and a slot pool of orders
//              with a free list, each level's queue linked by slot numbers
//   orders     order id -> book << kSlotBits | slot (XIdIndex)
//
// xo_pool_x19 packs a position as book << 24 | slot: 256 books of up to 16
// million orders. An options shard holds thousands of thin books, so here a
// position is book << 12 | slot: up to 2^20 books of 4,096 slots (the
// generator caps a book at 2,048 resting orders, v6_gen.hpp).
//
// The hand-written pool keeps the same records in std::vector and its two
// indexes outside the state (FibIndex: key and value per entry, load at most
// 1/2), which a receiver rebuilds after a snapshot.
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "hft/apply.hpp"
#include "hft/model.hpp"
#include "hft/pool.hpp"
#include "hft/xpool.hpp"
#include "contrib/trading/xbuffer_id_index.hpp"

namespace hft::v6 {

inline constexpr unsigned kSlotBits = 12;
inline constexpr std::uint32_t kSlotMask = (std::uint32_t(1) << kSlotBits) - 1;
inline constexpr std::size_t kMaxBookSlots = std::size_t(1) << kSlotBits;

// One feed message, 56 bytes. Actions:
//   'Q' quote: px/qty bid, px2/qty2 ask
//   'T' trade (no book): px, qty
//   'A' add order_id at px, side, qty
//   'X' cancel the whole order (qty: its shares)
//   'C' partial cancel of qty shares, 'F' execution of qty shares at px
// For X, C and F the message carries the order's price and side (the feed
// handler knows them, as for ITCH in itch.hpp); kRemovesOrder marks an
// update that leaves the order with no shares.
struct alignas(8) Msg {
    std::uint64_t contract;
    std::uint64_t order_id;
    std::uint64_t ts;  // ns from the open
    std::int64_t px;
    std::int64_t px2;
    std::uint32_t qty;
    std::uint32_t qty2;
    std::uint32_t seq;
    std::uint8_t action;
    std::uint8_t side;
    std::uint8_t flags;
    std::uint8_t pad;
};
static_assert(sizeof(Msg) == 56);

// One row of the quote table, 64 bytes.
struct alignas(8) Quote {
    std::uint64_t contract;  // id; 0 in a free slot
    std::uint64_t seq;       // the last message that changed this contract
    std::uint64_t ts;
    std::int64_t bid_px;
    std::int64_t ask_px;
    std::int64_t last_px;
    std::uint32_t bid_qty;
    std::uint32_t ask_qty;
    std::uint32_t volume;
    std::int32_t book;  // the contract's order book in the shard, -1: none
};
static_assert(sizeof(Quote) == 64);

// ---- The shard in one XBuffer ------------------------------------------------------
struct XShard {
    std::uint64_t seq;
    std::uint32_t shard;
    std::uint32_t pad;
    XVector<Quote> quotes;
    XIdIndex contracts;
    XVector<XPoolBook> books;  // instrument: the quote slot, symbol: the contract id
    XIdIndex orders;
    XVector<std::uint64_t> room;  // empty, reserved by --pad-mb only (a larger buffer, same content)
};

// ---- The hand-written pool -----------------------------------------------------------
struct StdBook {
    std::uint32_t instrument = 0;
    std::int32_t free_head = -1;
    std::uint64_t symbol = 0;
    std::vector<PoolLevel> bids;
    std::vector<PoolLevel> asks;
    std::vector<PoolOrder> pool;
};
struct StdShard {
    std::uint64_t seq = 0;
    std::uint32_t shard = 0;
    std::uint32_t pad = 0;
    std::vector<Quote> quotes;
    std::vector<StdBook> books;
};

// ---- Indexes ------------------------------------------------------------------------
// In the buffer: XIdIndex, the ids read from the records.
struct XIx {
    static auto quote_key(const XShard& s) {
        return [q = s.quotes.data(), n = s.quotes.size()](std::uint32_t r) {
            return r < n ? q[r].contract : XIdIndex::no_id;
        };
    }
    static auto order_key(const XShard& s) {
        return [b = s.books.data(), nb = s.books.size()](std::uint32_t r) {
            const std::uint32_t bi = r >> kSlotBits, i = r & kSlotMask;
            return bi < nb && i < b[bi].pool.size() ? b[bi].pool.data()[i].order.order_id : XIdIndex::no_id;
        };
    }
    static auto order_key_in(std::uint32_t book, const PoolOrder* pool, std::size_t n) {
        return [book, pool, n](std::uint32_t r) {
            return (r >> kSlotBits) == book && (r & kSlotMask) < n ? pool[r & kSlotMask].order.order_id : XIdIndex::no_id;
        };
    }
    void reserve(XShard& s, std::size_t contracts, std::size_t orders) {
        s.contracts.reserve(std::uint32_t(contracts), quote_key(s));
        s.orders.reserve(std::uint32_t(orders), order_key(s));
    }
    void add_contract(XShard& s, std::uint64_t id, std::uint32_t slot) {
        s.contracts.insert(id, slot, [&s](std::uint32_t r) { return quote_key(s)(r); });
    }
    [[gnu::always_inline]] std::uint32_t quote(const XShard& s, std::uint64_t id) const {
        return s.contracts.find(id, quote_key(s));
    }
    template <class T>
    [[gnu::always_inline]] void insert_order(XShard& s, std::uint64_t id, std::uint32_t book, std::uint32_t slot, const T&) {
        s.orders.insert(id, book << kSlotBits | slot, [&s](std::uint32_t r) { return order_key(s)(r); });
    }
    [[gnu::always_inline]] std::uint32_t find_order(const XShard& s, std::uint64_t id, std::uint32_t book) const {
        const auto& pool = s.books.data()[book].pool;
        return s.orders.find(id, order_key_in(book, pool.data(), pool.size())) & kSlotMask;
    }
    template <class T>
    void erase_order(XShard& s, std::uint64_t id, std::uint32_t book, const T&) {
        const PoolOrder* pool = s.books.data()[book].pool.data();
        const std::size_t n = s.books.data()[book].pool.size();
        (void)s.orders.erase(id, order_key(s), [book, pool, n](std::uint32_t r, std::uint64_t k) {
            return (r >> kSlotBits) == book && (r & kSlotMask) < n && pool[r & kSlotMask].order.order_id == k;
        });
    }
    void rebuild(const XShard&) {}  // comes with the snapshot
    std::size_t bytes() const { return 0; }  // in the buffer

    // The quote path through a lookup handle, taken at the start of each
    // edit: the contract index does not change during the session, and the
    // payload does not move inside an edit (a book message that grows the
    // buffer included).
    XIdIndex::Finder contracts_finder;
    Quote* quotes_at = nullptr;
    std::uint32_t quotes_n = 0;
    void begin(XShard& s) {
        contracts_finder = s.contracts.finder();
        quotes_at = s.quotes.data();
        quotes_n = s.quotes.size();
    }
    [[gnu::always_inline]] std::uint32_t quote_fast(std::uint64_t id) const {
        return contracts_finder.find(id, [q = quotes_at, n = quotes_n](std::uint32_t r) {
            return r < n ? q[r].contract : XIdIndex::no_id;
        });
    }
    [[gnu::always_inline]] Quote& quote_ref(XShard&, std::uint32_t qi) const { return quotes_at[qi]; }
};

// The hand-written pool's hash (pool.hpp's IdIndex: key and value per
// entry, linear probing, backward-shift deletion, load at most 1/2), with
// the home taken from the top bits of key * 0x9e3779b97f4a7c15 as XIdIndex
// does. pool.hpp takes bits 20 and up, which suits ITCH's sequential order
// references; contract ids are structured (underlying << 40 | ...), and in a
// table of 2^22 entries those bits see little of the underlying: a shard of
// 800 underlyings applied 1.6 times slower with it.
class FibIndex {
public:
    explicit FibIndex(std::size_t expected = 1 << 16) { rehash(expected * 2); }
    void clear() { std::fill(keys_.begin(), keys_.end(), 0); size_ = 0; }
    std::uint32_t& insert(std::uint64_t key) {
        if ((size_ + 1) * 2 > keys_.size()) rehash(keys_.size() * 2);
        std::size_t i = slot(key);
        while (keys_[i] != 0 && keys_[i] != key) i = (i + 1) & mask_;
        if (keys_[i] == 0) {
            keys_[i] = key;
            ++size_;
        }
        return vals_[i];
    }
    std::uint32_t find(std::uint64_t key) const {
        std::size_t i = slot(key);
        while (keys_[i] != key) i = (i + 1) & mask_;
        return vals_[i];
    }
    void erase(std::uint64_t key) {
        std::size_t i = slot(key);
        while (keys_[i] != key) i = (i + 1) & mask_;
        for (std::size_t j = i;;) {
            j = (j + 1) & mask_;
            if (keys_[j] == 0) break;
            const std::size_t home = slot(keys_[j]);
            if (((j - home) & mask_) >= ((j - i) & mask_)) {
                keys_[i] = keys_[j];
                vals_[i] = vals_[j];
                i = j;
            }
        }
        keys_[i] = 0;
        --size_;
    }
    std::size_t size() const { return size_; }
    std::size_t bytes() const { return keys_.size() * (sizeof(std::uint64_t) + sizeof(std::uint32_t)); }

private:
    std::size_t slot(std::uint64_t key) const { return std::size_t((key * 0x9e3779b97f4a7c15ull) >> shift_); }
    void rehash(std::size_t n) {
        std::size_t cap = 16;
        while (cap < n) cap <<= 1;
        std::vector<std::uint64_t> old_keys = std::move(keys_);
        std::vector<std::uint32_t> old_vals = std::move(vals_);
        keys_.assign(cap, 0);
        vals_.assign(cap, 0);
        mask_ = cap - 1;
        shift_ = unsigned(64 - std::countr_zero(cap));
        size_ = 0;
        for (std::size_t i = 0; i < old_keys.size(); ++i)
            if (old_keys[i]) insert(old_keys[i]) = old_vals[i];
    }
    std::vector<std::uint64_t> keys_;
    std::vector<std::uint32_t> vals_;
    std::size_t mask_ = 0, size_ = 0;
    unsigned shift_ = 60;
};

// Outside the state: the hand-written hash above.
struct StdIx {
    FibIndex contracts{16}, orders{16};
    std::size_t reserved_contracts = 16, reserved_orders = 16;
    void reserve(StdShard&, std::size_t nc, std::size_t no) {
        reserved_contracts = nc;
        reserved_orders = no;
        contracts = FibIndex(nc);
        orders = FibIndex(no);
    }
    void add_contract(StdShard&, std::uint64_t id, std::uint32_t slot) { contracts.insert(id) = slot; }
    [[gnu::always_inline]] std::uint32_t quote(const StdShard&, std::uint64_t id) const { return contracts.find(id); }
    template <class T>
    [[gnu::always_inline]] void insert_order(StdShard&, std::uint64_t id, std::uint32_t book, std::uint32_t slot, const T&) {
        orders.insert(id) = book << kSlotBits | slot;
    }
    [[gnu::always_inline]] std::uint32_t find_order(const StdShard&, std::uint64_t id, std::uint32_t) const {
        return orders.find(id) & kSlotMask;
    }
    template <class T>
    void erase_order(StdShard&, std::uint64_t id, std::uint32_t, const T&) { orders.erase(id); }
    // After a snapshot: every contract, and every resting order (walking the queues).
    void rebuild_contracts(const StdShard& s) {
        contracts.clear();
        for (std::size_t i = 0; i < s.quotes.size(); ++i) contracts.insert(s.quotes[i].contract) = std::uint32_t(i);
    }
    void rebuild_orders(const StdShard& s) {
        orders.clear();
        for (std::size_t bi = 0; bi < s.books.size(); ++bi) {
            const StdBook& b = s.books[bi];
            for (const auto* lv : {&b.bids, &b.asks})
                for (const PoolLevel& L : *lv)
                    for (std::int32_t o = L.head; o >= 0; o = b.pool[std::size_t(o)].next)
                        orders.insert(b.pool[std::size_t(o)].order.order_id) = std::uint32_t(bi) << kSlotBits | std::uint32_t(o);
        }
    }
    void rebuild(const StdShard& s) {
        rebuild_contracts(s);
        rebuild_orders(s);
    }
};

// ---- Applying a message ------------------------------------------------------------
template <class S, class Ix>
struct Applier {
    Ix ix;
    std::uint64_t growths = 0;  // a pool or level array outgrew its reservation (a copy: a stall)
    // With touches: mark the shard's sequence number on every message (true,
    // as xpool.hpp does) or leave it to the caller, once per period (false).
    bool touch_seq = true;

    // Before a run of messages (the XBuffer form takes its lookup handle).
    void begin(S& s) {
        if constexpr (requires { ix.begin(s); }) ix.begin(s);
    }

    template <class T = NoTouch>
    [[gnu::always_inline]] void apply(S& s, const Msg& m, const T& touch = {}) {
        std::uint32_t qi;
        Quote* qp;
        if constexpr (requires { ix.quote_fast(m.contract); }) {
            qi = ix.quote_fast(m.contract);
            qp = &ix.quote_ref(s, qi);
        } else {
            qi = ix.quote(s, m.contract);
            qp = &s.quotes.data()[qi];
        }
        Quote& q = *qp;
        switch (m.action) {
        case 'Q':
            q.bid_px = m.px;
            q.ask_px = m.px2;
            q.bid_qty = m.qty;
            q.ask_qty = m.qty2;
            break;
        case 'T':
            q.last_px = m.px;
            q.volume += m.qty;
            break;
        default:
            apply_book(s, std::uint32_t(q.book), m, touch);
            if (m.action == 'F') {
                qp->last_px = m.px;
                qp->volume += m.qty;
            }
            break;
        }
        qp->seq = m.seq;
        qp->ts = m.ts;
        touch(*qp);
        s.seq = m.seq;
        if constexpr (!std::is_same_v<T, NoTouch>) {
            if (touch_seq) touch.bytes(&s.seq, sizeof s.seq);
        }
    }

    template <class T>
    void apply_book(S& s, std::uint32_t bi, const Msg& m, const T& touch) {
        auto& b = s.books.data()[bi];
        const bool bid = m.side == 'B';
        auto& lv = bid ? b.bids : b.asks;
        long li = find_level(lv, m.px, bid);
        if (m.action == 'A') {
            if (li < 0) {
                li = ~li;
                if (lv.size() == lv.capacity()) ++growths;
                lv.insert(lv.begin() + li, PoolLevel{m.px, 0, 0, -1, -1, 0});
                touch(lv);
            }
            std::int32_t sl;
            if (b.free_head >= 0) {
                sl = b.free_head;
                b.free_head = b.pool.data()[sl].next;
            } else {
                sl = std::int32_t(b.pool.size());
                const auto* before = b.pool.data();
                b.pool.emplace_back();
                if (b.pool.data() != before) {
                    ++growths;
                    touch(b.pool);
                } else {
                    touch.bytes(&b.pool, sizeof b.pool);
                }
            }
            touch.bytes(&b.free_head, sizeof b.free_head);
            PoolOrder* pool = b.pool.data();
            PoolLevel& L = lv[std::size_t(li)];
            pool[sl] = PoolOrder{Order{m.order_id, m.ts, m.px, m.qty, m.side, 0, 0}, -1, L.tail};
            touch(pool[sl]);
            if (L.tail >= 0) {
                pool[L.tail].next = sl;
                touch.bytes(&pool[L.tail].next, sizeof(std::int32_t));
            } else {
                L.head = sl;
            }
            L.tail = sl;
            L.qty += m.qty;
            ++L.count;
            touch(L);
            ix.insert_order(s, m.order_id, bi, std::uint32_t(sl), touch);
            return;
        }
        const auto sl = std::int32_t(ix.find_order(s, m.order_id, bi));
        PoolLevel& L = lv[std::size_t(li)];
        PoolOrder* pool = b.pool.data();
        PoolOrder& po = pool[sl];
        L.qty -= m.qty;
        if (!(m.flags & kRemovesOrder)) {
            po.order.qty -= m.qty;
            touch(po.order.qty);
            touch(L);
            return;
        }
        if (po.prev >= 0) {
            pool[po.prev].next = po.next;
            touch.bytes(&pool[po.prev].next, sizeof(std::int32_t));
        } else {
            L.head = po.next;
        }
        if (po.next >= 0) {
            pool[po.next].prev = po.prev;
            touch.bytes(&pool[po.next].prev, sizeof(std::int32_t));
        } else {
            L.tail = po.prev;
        }
        po.next = b.free_head;
        touch.bytes(&po.next, sizeof po.next);
        b.free_head = sl;
        touch.bytes(&b.free_head, sizeof b.free_head);
        ix.erase_order(s, m.order_id, bi, touch);
        if (--L.count == 0) {
            lv.erase(lv.begin() + li);
            touch(lv);
        } else {
            touch(L);
        }
    }
};

// ---- Digest (every quote and every book's queues, in order) ------------------------
template <class S>
std::uint64_t digest(const S& s) {
    std::uint64_t h = mix(1469598103934665603ull, s.seq);
    const Quote* q = s.quotes.data();
    for (std::size_t i = 0; i < s.quotes.size(); ++i) {
        h = mix(mix(mix(h, q[i].contract), q[i].seq), q[i].ts);
        h = mix(mix(mix(h, std::uint64_t(q[i].bid_px)), std::uint64_t(q[i].ask_px)), std::uint64_t(q[i].last_px));
        h = mix(mix(h, std::uint64_t(q[i].bid_qty) << 32 | q[i].ask_qty), std::uint64_t(q[i].volume) << 32 | std::uint32_t(q[i].book));
    }
    for (std::size_t bi = 0; bi < s.books.size(); ++bi) {
        const auto& b = s.books.data()[bi];
        const PoolOrder* pool = b.pool.data();
        h = mix(mix(h, b.instrument), b.symbol);
        for (const auto* lv : {&b.bids, &b.asks}) {
            h = mix(h, lv->size());
            for (long i = long(lv->size()) - 1; i >= 0; --i) {
                const PoolLevel& L = lv->data()[std::size_t(i)];
                h = mix(mix(mix(h, std::uint64_t(L.price)), L.qty), L.count);
                for (std::int32_t o = L.head; o >= 0; o = pool[o].next) h = digest_order(h, pool[o].order);
            }
        }
    }
    return h;
}

}  // namespace hft::v6

XBUFFER_RECORD(hft::v6::Quote, contract, seq, ts, bid_px, ask_px, last_px, bid_qty, ask_qty, volume, book)
XBUFFER_RECORD(hft::v6::XShard, seq, shard, pad, quotes, contracts, books, orders, room)
XBUFFER_REGISTER_SCHEMA_NAME(hft::v6::XShard, "hft.v6.XShard.v1")
