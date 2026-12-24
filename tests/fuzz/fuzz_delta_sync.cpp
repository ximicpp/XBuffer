// libFuzzer target for the delta sync receiver (xbuffer_delta.hpp, docs/DELTA_SYNC.md):
// XReceiver<from_server>::apply_delta on a replica that holds a state. Its parse and patch stay in
// bounds on any input (ASan), although no link takes deltas from a peer it does not trust.
//
// Every apply goes through apply_checked(), which requires:
//   - a rejected delta leaves the replica (payload, free blocks, contents) and the cursor exactly as
//     they were (a key delta rejected after its header checks may instead leave the replica empty and
//     the cursor cleared);
//   - an accepted delta whose image verifies leaves a payload whose save_verified() wire loads and
//     re-saves byte-identically. One whose image does not verify is dropped unread, as is one above
//     the harness's limit (the receiver raises the maximum);
//   - built with XBUFFER_TEST_DELTA_WIRE_PATH (fuzz_delta_wire_path, the whole executable,
//     contrib/portable first): the big-endian receive path (copy, patch, digest, install; the
//     conversions are empty on a little-endian host), taken on another clone, ends as the usual one,
//     up to kWireLimit: a few bytes can declare a payload of 2 GB, and this path writes every byte.
//
// The first input byte picks the schema (bit 0: the fuzz model fz::Root of
// v2_fuzz_core.hpp, or a viewport-like vector of unit records) and the mode
// (bits 1-2):
//   0 raw: the rest of the input is the block or run section of a delta to
//     the replica's next version, behind a header the harness writes (so the
//     input passes the stream and version checks and reaches the block and
//     run parsers and the checks of section 3). Flags come from the input.
//   1 stream: the input drives a sequence of sender steps (mutations, sender
//     relayouts, options, baseline resets); each real delta is applied, after up to a
//     few input-chosen corruptions of it that are applied first. The real
//     delta must apply and make the replica the sender's byte for byte.
//   2 bare: the input is a whole delta (header included), applied to the
//     replica, and to an empty buffer as a key delta.
//   3 key: the input is the body of a key delta (header and fingerprint
//     written by the harness) applied to the replica and to an empty buffer.
// The state the replica holds is built from the second input byte (a seed)
// before the input applies, so a saved crash replays alone.
//
// Build: -DXBUFFER_BUILD_FUZZERS=ON (libFuzzer); fuzz_delta_sync_replay is the
// same file linked with replay_main.cpp (any compiler).
#include "v2_fuzz_core.hpp"
#include "../support/checked_delta.hpp"

#include <span>

namespace dfz {
struct Unit {
    std::uint32_t id{};
    std::uint32_t owner{};
    std::int32_t x{};
    std::int32_t y{};
    std::int32_t hp{};
    std::uint32_t state{};
    bool alive{};
    xo::XString name;
    xo::XVector<std::uint16_t> buffs;
};
struct View {
    std::uint32_t tick{};
    std::uint32_t live{};
    xo::XVector<Unit> slots;
    xo::XSet<std::uint32_t> watched;
    xo::XMap<std::uint32_t, std::int64_t> score;
};
} // namespace dfz
XBUFFER_RECORD(dfz::Unit, id, owner, x, y, hp, state, alive, name, buffs)
XBUFFER_RECORD(dfz::View, tick, live, slots, watched, score)
XBUFFER_REGISTER_SCHEMA_NAME(dfz::View, "fuzz.delta.view")

namespace {
// Input reader: bytes past the end read as 0.
struct In {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t at = 0;
    std::uint8_t u8() { return at < n ? p[at++] : 0; }
    std::uint32_t u16() { return u8() | std::uint32_t(u8()) << 8; }
    std::uint64_t u64() { std::uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= std::uint64_t(u8()) << (8 * i); return v; }
    std::size_t left() const { return at < n ? n - at : 0; }
    std::string rest() { std::string s(reinterpret_cast<const char*>(p + at), left()); at = n; return s; }
    std::string take(std::size_t k) { k = std::min(k, left()); std::string s(reinterpret_cast<const char*>(p + at), k); at += k; return s; }
};

void need(bool ok, const std::string& what) { if (!ok) fail("delta: " + what); }

std::string payload_of(const xo::XUntypedBuffer& b) {
    const auto* sm = b.arena();
    if (!sm) return {};
    return std::string(static_cast<const char*>(b.get_address()), static_cast<std::size_t>(sm->used_end));
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> holes_of(const xo::XUntypedBuffer& b) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    if (!b.arena()) return out;
    b.for_each_free_block([&](xo::XBufferCore::WireHole h) { out.emplace_back(h.offset, h.bytes); });
    std::sort(out.begin(), out.end());
    return out;
}
// The typed buffers of these targets reach the payload through raw().
template <class T> std::string payload_of(const xo::XBuffer<T>& b) { return payload_of(b.raw()); }
template <class T> std::vector<std::pair<std::uint32_t, std::uint32_t>> holes_of(const xo::XBuffer<T>& b) {
    return holes_of(b.raw());
}

std::string dump(const dfz::View& v) {
    std::string s = std::to_string(v.tick) + "|" + std::to_string(v.live) + "|";
    for (const auto& u : v.slots) {
        s += std::to_string(u.id) + "," + std::to_string(u.owner) + "," + std::to_string(u.x) + "," +
             std::to_string(u.y) + "," + std::to_string(u.hp) + "," + std::to_string(u.state) + (u.alive ? "A" : "D") +
             std::string(u.name.view()) + "[";
        for (auto b : u.buffs) s += std::to_string(b) + ",";
        s += "]";
    }
    s += "|";
    for (auto w : v.watched) s += std::to_string(w) + ",";
    s += "|";
    for (const auto& kv : v.score) s += std::to_string(kv.first) + "=" + std::to_string(kv.second) + ";";
    return s;
}

template <class Root>
bool has_state(xo::XBuffer<Root>& b) { return b.raw().arena() && b.has_root(); }

#if defined(XBUFFER_TEST_DELTA_WIRE_PATH)
constexpr std::uint64_t kWireLimit = 16 * kLimit;
// The payload size a delta's header declares, 0 when it declares none.
std::uint64_t declared_bytes(const std::string& d) {
    if (d.size() < xo::XDELTA_HEADER_FIXED || (std::uint8_t(d[3]) & xo::XDELTA_FLAG_EXTENT) == 0) return 0;
    const auto* q = reinterpret_cast<const unsigned char*>(d.data()) + xo::XDELTA_HEADER_FIXED;
    const auto* const end = reinterpret_cast<const unsigned char*>(d.data()) + d.size();
    std::uint32_t version = 0, words = 0;
    if ((std::uint8_t(d[3]) & xo::XDELTA_FLAG_RUNS) != 0) {
        if (end - q < 4) return 0;
        q += 4;
    } else if (!xo::detail::delta_get_varint(q, end, version)) {
        return 0;
    }
    return xo::detail::delta_get_varint(q, end, words) ? std::uint64_t(words) * 8 : 0;
}
#endif

template <class Root>
std::string dump_of(xo::XBuffer<Root>& b) { return has_state(b) ? dump(b.plain_root()) : std::string("<none>"); }

// XBUFFER_FUZZ_STATS=1: at exit, applies by outcome, to see what a corpus reaches.
struct Stats {
    std::size_t rejected = 0, verified = 0, dropped = 0;
    ~Stats() {
        const char* e = std::getenv("XBUFFER_FUZZ_STATS");
        if (!e || !*e) return;
        std::fprintf(stderr, "fuzz_delta_sync: rejected %zu, accepted %zu, accepted and dropped unread %zu\n",
                     rejected, verified, dropped);
    }
} g_stats;

// One apply with the checks of the header comment. A delta that is accepted and dropped gives an
// error, with `rep` and `cur` as before.
template <class Root>
xo::XStatus apply_checked(xo::XBuffer<Root>& rep, const std::string& d, xo::XDeltaCursor& cur,
                          const std::string& where) {
    const bool had = has_state(rep);
    const auto before = payload_of(rep);
    const auto before_holes = holes_of(rep);
    const auto before_dump = dump_of(rep);
    const auto before_cur = cur;
    const bool key = d.size() > 3 && (static_cast<unsigned char>(d[3]) & 1u);
    const auto copy_of = [&](xo::XBuffer<Root>& b) {
        return had ? b.clone()
                   : xo::XBuffer<Root>(xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kLimit)));
    };
    auto saved = copy_of(rep);
    const auto rejected = [&](const std::string& path, const xo::XStatus& status, xo::XBuffer<Root>& buf,
                              const xo::XDeltaCursor& cursor) {
        need(status.code() != xo::XErrc::ok && !status.error().message.empty(), path + "rejected without a code and message");
        const bool unchanged = payload_of(buf) == before && holes_of(buf) == before_holes && dump_of(buf) == before_dump &&
                               cursor.version() == before_cur.version() && cursor.stream() == before_cur.stream();
        const bool cleared = key && !has_state(buf) && cursor.version() == 0;
        need(unchanged || cleared, path + "a rejected delta changed the replica or the cursor (" + status.error().message + ")");
    };

    static xo::XReceiver<xo::XLink::from_server> rx(xo::XUntypedBuffer::maximum_capacity(kLimit));
    const xo::XStatus r = rx.apply_delta(rep, d, cur);
    if (!r) rejected(where + ": ", r, rep, cur);

#if defined(XBUFFER_TEST_DELTA_WIRE_PATH)
    if (declared_bytes(d) <= kWireLimit) {
        const std::string path = where + ": big-endian path: ";
        auto wire = copy_of(saved);
        auto wire_cur = before_cur;
        xo::detail::DeltaAccess::test_wire_path() = true;
        const xo::XStatus w = rx.apply_delta(wire, d, wire_cur);
        xo::detail::DeltaAccess::test_wire_path() = false;
        need(bool(w) == bool(r), path + (w ? std::string("accepted") : "rejected (" + w.error().message + ")") +
             " where the usual path " + (r ? std::string("accepted") : "rejected (" + r.error().message + ")"));
        if (w) {
            // A payload past the harness's limit is compared by size.
            const auto used = rep.raw().arena()->used_end;
            need(wire.raw().arena()->used_end == used && (used > kLimit || payload_of(wire) == payload_of(rep)),
                 path + "a different payload");
            need(wire_cur.version() == cur.version() && wire_cur.stream() == cur.stream(),
                 path + "moved the cursor differently");
        } else {
            need(w.code() == r.code(), path + "another error: " + w.error().message + " / " + r.error().message);
            rejected(path, w, wire, wire_cur);
        }
    }
#endif
    if (!r) {
        ++g_stats.rejected;
        return r;
    }

    need(has_state(rep), where + ": an accepted delta left no root");
    const xo::XStatus verdict = rep.raw().arena()->used_end > kLimit
                                    ? xo::XStatus(xo::XError{xo::XErrc::capacity_exceeded, "above the harness's limit"})
                                    : xbuffer_test::verify_image<Root>(rep.raw());
    if (!verdict) {
        ++g_stats.dropped;
        rep = std::move(saved);
        cur = before_cur;
        return verdict;
    }
    ++g_stats.verified;
    const auto wire = rep.save_verified();
    auto again = typed_load<Root>(wire);
    need(bool(again), where + ": the image verifies, its saved wire does not load");
    need(again->save_verified() == wire, where + ": accepted payload does not re-save byte-identically");
    need(dump(again->plain_root()) == dump(rep.plain_root()), where + ": accepted payload reads differently after a load");
    return r;
}

// ---------------------------------------------------------------------------
// Senders: fill and mutate, per schema.
// ---------------------------------------------------------------------------
void fill(fz::Root& r, std::mt19937_64& rng) {
    r.epoch = rng();
    r.title = random_text(rng, 30);
    for (int i = int(rng() % 9); i > 0; --i) {
        auto& it = r.items.emplace_back();
        it.id = std::uint32_t(rng());
        it.flag = rng() & 1;
        it.name = random_text(rng, 30);
        for (int j = int(rng() % 7); j > 0; --j) it.vals.push_back(std::uint16_t(rng()));
    }
    for (int i = int(rng() % 5); i > 0; --i) r.tags.emplace_back(random_text(rng, 20), r.tags.get_stored_allocator());
    for (int i = int(rng() % 6); i > 0; --i) r.keys.insert(std::uint32_t(rng() % 1000));
    for (int i = int(rng() % 4); i > 0; --i)
        r.attrs.insert_or_assign(std::string_view(random_text(rng, 14)), std::uint64_t(rng()));
}

// Structure-keeping changes, then sometimes structural ones.
void mutate(fz::Root& r, std::mt19937_64& rng, unsigned kind) {
    if (kind % 4 == 3) { mutate_valid(r, rng); return; }
    for (int n = 1 + int(rng() % 4); n > 0; --n) {
        switch (rng() % 8) {
        case 0: r.epoch = rng(); break;
        case 1: if (!r.items.empty()) r.items[rng() % r.items.size()].id = std::uint32_t(rng()); break;
        case 2: if (!r.items.empty()) { auto& it = r.items[rng() % r.items.size()]; it.flag = !it.flag; } break;
        case 3:
            if (!r.items.empty()) {
                auto& it = r.items[rng() % r.items.size()];
                if (!it.vals.empty()) it.vals[rng() % it.vals.size()] = std::uint16_t(rng());
            }
            break;
        case 4:
            if (!r.items.empty()) r.items[rng() % r.items.size()].name = random_text(rng, rng() % 2 ? 10 : 40);
            break;
        case 5: if (!r.attrs.empty()) r.attrs.begin()->second = rng(); break;
        case 6:
            if (rng() % 2) r.keys.insert(std::uint32_t(rng() % 1000));
            else if (!r.keys.empty()) r.keys.erase(*(r.keys.begin() + std::ptrdiff_t(rng() % r.keys.size())));
            break;
        case 7:
            if (!r.items.empty()) {
                auto& it = r.items[rng() % r.items.size()];
                if (rng() % 2 || it.vals.empty()) it.vals.push_back(std::uint16_t(rng()));
                else it.vals.pop_back();
            }
            break;
        }
    }
}

void fill_unit(dfz::Unit& u, std::mt19937_64& rng) {
    u.id = std::uint32_t(rng());
    u.owner = std::uint32_t(rng() % 8);
    u.x = std::int32_t(rng() % 2000);
    u.y = std::int32_t(rng() % 2000);
    u.hp = std::int32_t(rng() % 1000);
    u.state = 1 + std::uint32_t(rng() % 4);
    u.alive = rng() & 1;
    u.name = random_text(rng, rng() % 2 ? 10 : 30);
    for (int j = int(rng() % 4); j > 0; --j) u.buffs.push_back(std::uint16_t(rng()));
}

void fill(dfz::View& v, std::mt19937_64& rng) {
    v.tick = std::uint32_t(rng());
    if (rng() % 2) v.slots.reserve(4 + rng() % 12);
    for (int i = int(rng() % 10); i > 0; --i) fill_unit(v.slots.emplace_back(), rng);
    v.live = std::uint32_t(v.slots.size());
    for (int i = int(rng() % 5); i > 0; --i) v.watched.insert(std::uint32_t(rng() % 500));
    for (int i = int(rng() % 4); i > 0; --i) v.score.insert_or_assign(std::uint32_t(rng() % 50), std::int64_t(rng()));
}

void mutate(dfz::View& v, std::mt19937_64& rng, unsigned kind) {
    const bool structural = kind % 4 == 3;
    for (int n = 1 + int(rng() % 5); n > 0; --n) {
        switch (rng() % (structural ? 13 : 8)) {
        case 0: ++v.tick; break;
        case 1: if (!v.slots.empty()) { auto& u = v.slots[rng() % v.slots.size()]; u.x += 1 + int(rng() % 5); u.y -= 2; } break;
        case 2: if (!v.slots.empty()) v.slots[rng() % v.slots.size()].hp -= int(rng() % 40); break;
        case 3: if (!v.slots.empty()) { auto& u = v.slots[rng() % v.slots.size()]; u.alive = !u.alive; } break;
        case 4: if (!v.slots.empty()) v.slots[rng() % v.slots.size()].state = std::uint32_t(rng() % 5); break;
        case 5:
            if (!v.slots.empty()) {
                auto& b = v.slots[rng() % v.slots.size()].buffs;
                if (!b.empty()) b[rng() % b.size()] = std::uint16_t(rng());
            }
            break;
        case 6: if (!v.slots.empty()) v.slots[rng() % v.slots.size()].name = random_text(rng, 10); break;
        case 7: if (!v.score.empty()) v.score.begin()->second += 1; break;
        // Structural: records appended (within capacity or past it), erased
        // from the middle, popped; heap strings; set and map inserts.
        case 8: fill_unit(v.slots.emplace_back(), rng); ++v.live; break;
        case 9: if (!v.slots.empty()) { v.slots.erase(v.slots.begin() + std::ptrdiff_t(rng() % v.slots.size())); --v.live; } break;
        case 10: if (!v.slots.empty()) { v.slots.pop_back(); --v.live; } break;
        case 11: if (!v.slots.empty()) v.slots[rng() % v.slots.size()].name = random_text(rng, 40); break;
        case 12:
            if (rng() % 2) v.watched.insert(std::uint32_t(rng() % 500));
            else v.score.insert_or_assign(std::uint32_t(rng() % 50), std::int64_t(rng()));
            if (!v.slots.empty()) v.slots[rng() % v.slots.size()].buffs.push_back(std::uint16_t(rng()));
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Fixture: a sender, its baseline and a replica that holds the sender's
// state after a key delta and `warm` further deltas.
// ---------------------------------------------------------------------------
template <class Root>
struct Fixture {
    xo::XBuffer<Root> src;
    xo::XDeltaBaseline base;
    xo::XBuffer<Root> rep;
    xo::XDeltaCursor cur;
    std::mt19937_64 rng;

    Fixture(std::uint8_t seed, unsigned warm)
        : src(xo::XBuffer<Root>::create(4096, xo::XUntypedBuffer::maximum_capacity(kLimit).with_growth(xo::XGrowPolicy::Automatic))),
          base(0x5eedull * 2 + 1 + seed * 2ull),
          rep(xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kLimit))),
          rng(0xde17a000ull + seed) {
        fill(src.plain_root(), rng);
        for (unsigned step = 0; step <= warm; ++step) {
            if (step) mutate(src.plain_root(), rng, unsigned(rng()));
            std::string d;
            const auto stats = src.save_delta_into(d, base);
            if (stats.empty) continue;
            auto r = xbuffer_test::apply_checked(rep, d, cur);
            if (!r) fail("delta: fixture delta rejected: " + r.error().message);
        }
        if (payload_of(src) != payload_of(rep)) fail("delta: fixture replica differs from the sender");
    }
};

std::string varint(std::uint64_t v) {
    std::string out;
    for (; v >= 0x80; v >>= 7) out += char(0x80 | (v & 0x7F));
    return out + char(v);
}

// Header of a delta to the cursor's next version, flags from the input (a
// run frame with RUNS: the version as a u32), in the order of the format:
// with EXTENT the used size (from the input, often the replica's own), a
// block frame's block count, a key delta's fingerprint, with DIGEST the
// digest (the input's, or 0).
template <class Root>
std::string header_for(Fixture<Root>& f, In& in, std::uint8_t flags, bool key) {
    std::string h = {'X', 'D', char(0x20), char(flags)};
    std::uint64_t stream = f.cur.stream();
    std::uint32_t version = f.cur.version() + 1;
    const std::uint8_t tweak = in.u8();
    if (tweak == 0xff) stream = in.u64();          // another stream
    if (tweak == 0xfe) version = in.u16();         // another version
    h.append(reinterpret_cast<const char*>(&stream), 8);
    if (flags & 2u) h.append(reinterpret_cast<const char*>(&version), 4);
    else h += varint(version);
    if (flags & 8u) {
        const auto* sm = f.rep.raw().arena();
        std::uint64_t used = sm ? (sm->used_end - xo::XWIRE_PAYLOAD_BEGIN) / 8 : 0;
        const std::uint8_t e = in.u8();
        if (e & 1) used = in.u16();
        else if (e & 2) used += in.u8();
        h += varint(used);
    }
    if (!(flags & 2u)) h += varint(in.u8() % (key ? 16 : 8));  // block count
    if (key) {
        std::uint64_t hash = xo::detail::wire_schema_hash<Root>(), type = xo::detail::wire_root_type_id<Root>();
        if (in.u8() == 0xff) hash ^= 1;
        h.append(reinterpret_cast<const char*>(&hash), 8);
        h.append(reinterpret_cast<const char*>(&type), 8);
    }
    if (flags & 4u) {
        std::uint64_t dg = in.u8() == 0 ? in.u64() : 0;
        h.append(reinterpret_cast<const char*>(&dg), 8);
    }
    return h;
}

template <class Root>
void run_raw(std::uint8_t seed, In& in) {
    Fixture<Root> f(seed, in.u8() % 4);
    const std::uint8_t flags = in.u8() & 0x0e; // RUNS, DIGEST, EXTENT; not KEY
    std::string d = header_for(f, in, flags, false);
    d += in.rest();                                // block or run section
    apply_checked(f.rep, d, f.cur, "raw");
}

template <class Root>
void run_key(std::uint8_t seed, In& in) {
    Fixture<Root> f(seed, in.u8() % 2);
    const std::uint8_t flags = std::uint8_t(1u | 8u | (in.u8() & 4u));
    std::string d = header_for(f, in, flags, true);
    d += in.rest();
    apply_checked(f.rep, d, f.cur, "key onto replica");
    xo::XBuffer<Root> empty{xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kLimit))};
    xo::XDeltaCursor ec;
    apply_checked(empty, d, ec, "key onto empty");
}

template <class Root>
void run_bare(std::uint8_t seed, In& in) {
    Fixture<Root> f(seed, in.u8() % 3);
    const std::string d = in.rest();
    apply_checked(f.rep, d, f.cur, "bare onto replica");
    xo::XBuffer<Root> empty{xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kLimit))};
    xo::XDeltaCursor ec;
    apply_checked(empty, d, ec, "bare onto empty");
}

template <class Root>
void run_stream(std::uint8_t seed, In& in) {
    Fixture<Root> f(seed, in.u8() % 3);
    for (int step = 0; step < 24 && in.left(); ++step) {
        const std::string where = "stream step " + std::to_string(step);
        const std::uint8_t op = in.u8();
        f.rng.seed(0x51e9ull * (step + 1) + in.u16());
        if (op % 16 == 0) f.base.reset();
        else if (op % 16 == 1) { f.src.reset(); fill(f.src.plain_root(), f.rng); }
        else if (op % 16 != 2) {
            mutate(f.src.plain_root(), f.rng, op >> 4);
            // The sender relayouts its content (XUntypedBuffer::relayout): the next
            // delta of a copy baseline compares everything, a touches one
            // sends a key delta, and the replica takes the new layout.
            if (op % 16 == 3) {
                const auto r = f.src.relayout();
                need(bool(r), where + ": relayout failed: " + (r ? std::string() : r.error().message));
            }
        }
        xo::XDeltaOptions o;
        o.digest = op & 0x20;
        o.whole_blocks = (op & 0xc0) == 0xc0;
        std::string d;
        const auto stats = f.src.save_delta_into(d, f.base, o);
        if (stats.empty) {
            need(payload_of(f.src) == payload_of(f.rep), where + ": empty delta although the payload changed");
            continue;
        }
        // Corruptions chosen by the input, each applied to the replica first,
        // with a copy of its cursor.
        for (int k = in.u8() % 4; k > 0 && !d.empty(); --k) {
            std::string bad = d;
            const std::uint8_t how = in.u8();
            const std::size_t pos = in.u16() % bad.size();
            switch (how % 5) {
            case 0: bad[pos] ^= char(1u << (how >> 5)); break;
            case 1: bad[pos] = char(in.u8()); break;
            case 2: bad.resize(pos); break;
            case 3: bad.insert(pos, in.take(1 + how % 8)); break;
            case 4: bad.erase(pos, 1 + how % 8); break;
            }
            if (bad == d) continue;
            auto saved = f.rep.clone();
            auto tc = f.cur;
            auto r = apply_checked(f.rep, bad, tc, where + " corrupted");
            if (r) {
                // The digest vouches for the result only while the corrupted
                // delta still carries it. A corruption that clears DIGEST in
                // the flags (byte 3) leaves a delta without a digest, which
                // may verify and apply to another result: the digest is a
                // hash of the result (docs/DELTA_SYNC.md), not of the delta.
                const bool still_digest = bad.size() > 3 && (std::uint8_t(bad[3]) & 4u) != 0;
                if (o.digest && !stats.key && still_digest)
                    need(payload_of(f.rep) == payload_of(f.src), where + ": a digest delta accepted another result");
                f.rep = std::move(saved);
            } else if (!has_state(f.rep)) {
                f.rep = std::move(saved); // rejected key delta: replica emptied
            }
        }
        auto r = apply_checked(f.rep, d, f.cur, where);
        need(bool(r), where + ": a real delta was rejected: " + (r ? std::string() : r.error().message));
        need(payload_of(f.src) == payload_of(f.rep), where + ": replica payload differs from the sender's");
        need(holes_of(f.src) == holes_of(f.rep), where + ": replica hole set differs from the sender's");
        need(dump(f.src.plain_root()) == dump(f.rep.plain_root()), where + ": replica contents differ");
        need(f.cur.version() == f.base.version() && f.cur.stream() == f.base.stream(), where + ": cursor does not follow");
    }
}

template <class Root>
void run(std::uint8_t mode, std::uint8_t seed, In& in) {
    switch (mode) {
    case 0: run_raw<Root>(seed, in); break;
    case 1: run_stream<Root>(seed, in); break;
    case 2: run_bare<Root>(seed, in); break;
    default: run_key<Root>(seed, in); break;
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 2) return 0;
    In in{data, size};
    const std::uint8_t sel = in.u8();
    const std::uint8_t seed = in.u8() % 32;
    if (sel & 1) run<dfz::View>((sel >> 1) & 3, seed, in);
    else run<fz::Root>((sel >> 1) & 3, seed, in);
    return 0;
}

// Seeds: for each schema and mode a few inputs, plus every mode's real
// deltas written as bare inputs (mode 2), so the fuzzer starts from valid
// block and hole sections.
extern "C" int XBufferFuzzWriteSeeds(const char* dir) {
    std::filesystem::create_directories(dir);
    std::size_t count = 0;
    auto put = [&](const std::string& bytes) {
        const std::string path = std::string(dir) + "/seed-" + std::to_string(count++);
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f || std::fwrite(bytes.data(), 1, bytes.size(), f) != bytes.size() || std::fclose(f) != 0) {
            std::cerr << "fuzz_delta_sync: cannot write " << path << "\n";
            std::exit(2);
        }
    };
    std::mt19937_64 rng(20261104);
    for (int schema = 0; schema < 2; ++schema) {
        for (int mode = 0; mode < 4; ++mode) {
            for (int k = 0; k < 6; ++k) {
                std::string s = {char(schema | mode << 1), char(k * 5)};
                const int len = 8 + int(rng() % 120);
                for (int i = 0; i < len; ++i) s += char(rng());
                put(s);
            }
        }
        // Streams whose steps mutate structurally and relayout the sender
        // (op 0x33), between plain mutations (op 0x34); no corruption.
        for (int k = 0; k < 4; ++k) {
            std::string s = {char(schema | 1 << 1), char(k * 7), char(k % 3)};
            for (int step = 0; step < 12; ++step) {
                s += char(step % 3 == 2 ? 0x33 : 0x34);
                s += char(rng());
                s += char(rng());
                s += char(0);
            }
            put(s);
        }
        // Bare real deltas: the fixture's next delta, written whole.
        for (std::uint8_t seed = 0; seed < 8; ++seed) {
            auto bare = [&](auto tag) {
                using Root = typename decltype(tag)::type;
                Fixture<Root> f(seed, 1);
                mutate(f.src.plain_root(), f.rng, seed);
                xo::XDeltaOptions o;
                o.digest = seed & 1;
                o.whole_blocks = seed & 2;
                std::string d;
                (void)f.src.save_delta_into(d, f.base, o);
                if (d.empty()) return;
                // Mode 2 rebuilds the fixture with warm = in.u8() % 3: the
                // byte 1 (warm 1) matches the fixture above.
                put(std::string{char(schema | 2 << 1), char(seed), char(1)} + d);
            };
            if (schema) bare(std::type_identity<dfz::View>{}); else bare(std::type_identity<fz::Root>{});
        }
    }
    std::cout << "fuzz_delta_sync: wrote " << count << " seeds to " << dir << "\n";
    return 0;
}
