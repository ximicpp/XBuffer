// A delta that announces a payload larger than the replica's maximum
// capacity is refused with capacity_exceeded before anything is sized for
// it (pre-release fuzz 3.5.0, input tests/fuzz/regressions/delta_sync/
// 509a8c24e3): the map of checked bytes is about a third of the announced
// payload, and was allocated before the arena's growth was refused. Key and
// non-key deltas, block and run frames, the full check; the replica and the
// cursor are left as they were, and no single allocation during the apply is
// larger than 1 MiB. The trust tier admit of a trusted link raises the
// maximum and applies such a delta (XReceiver): nothing on the heap is sized
// for it either, and when it fails (no address space for the payload) the
// replica, the cursor and the maximum are as they were.
// An apply whose n-th allocation fails, for every n: it goes through with a
// longer check or is refused with the replica as it was, and never ends the
// program. Not in NO_EXCEPTIONS_TESTS: the hook on operator new throws.
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <vector>

// The snapshot comparison of big-endian test builds allocates after a delta is
// applied: refused there, an applied delta would look like a refused one.
#undef XBUFFER_TEST_DELTA_SNAPSHOTS
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

namespace xo = xbuffer;

namespace host {
bool track = false;
std::size_t largest = 0;
int fail_at = 0;  // the allocation to refuse, counted down (0: none)
}
void* operator new(std::size_t n) {
    if (host::fail_at > 0 && --host::fail_at == 0) throw std::bad_alloc();
    if (host::track && n > host::largest) host::largest = n;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

namespace dc {
struct Item {
    std::uint32_t id{};
    xo::XString name;
    xo::XVector<std::uint32_t> vals;
};
struct Root {
    std::uint32_t epoch{};
    xo::XVector<Item> items;
};
} // namespace dc
XBUFFER_RECORD(dc::Item, id, name, vals)
XBUFFER_RECORD(dc::Root, epoch, items)
XBUFFER_REGISTER_SCHEMA_NAME(dc::Root, "test.delta.capacity")

namespace {
using Buffer = xo::XBuffer<dc::Root>;
constexpr std::size_t kHeaderFixed = 12;    // 'X' 'D', format, flags, stream
constexpr std::size_t kRunHeader = 16;      // a run frame's: then the version (u32)
constexpr std::uint8_t kFlagRuns = 2;
constexpr std::uint8_t kFlagExtent = 8;
constexpr std::size_t kHuge = std::size_t(1) << 30;  // 1 GiB announced
constexpr std::size_t kReplicaCap = 64 * 1024;

int failures = 0;
void need(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

std::string varint(std::uint64_t v) {
    std::string s;
    while (v >= 0x80) { s += char(std::uint8_t(v) | 0x80); v >>= 7; }
    s += char(v);
    return s;
}
std::uint64_t get_varint(const std::string& d, std::size_t& at) {
    std::uint64_t v = 0;
    for (int shift = 0;; shift += 7) {
        const auto b = std::uint8_t(d.at(at++));
        v |= std::uint64_t(b & 0x7F) << shift;
        if (!(b & 0x80)) return v;
    }
}

// The same delta announcing a payload of `used` bytes (EXTENT: (used -
// 40) / 8 after the version).
std::string announce(const std::string& d, std::size_t used) {
    const auto flags = std::uint8_t(d[3]);
    std::size_t at = kHeaderFixed;
    std::string version;
    if (flags & kFlagRuns) {
        version = d.substr(kHeaderFixed, 4);
        at = kRunHeader;
    } else {
        version = varint(get_varint(d, at));
    }
    if (flags & kFlagExtent) (void)get_varint(d, at);
    std::string out = d.substr(0, kHeaderFixed);
    out[3] = char(flags | kFlagExtent);
    out += version + varint((used - 40) / 8) + d.substr(at);
    return out;
}

void fill(dc::Root& r, int n) {
    for (int i = 0; i < n; ++i) {
        auto& it = r.items.emplace_back();
        it.id = std::uint32_t(i);
        it.name = "item name long enough for the heap " + std::to_string(i);
        for (int k = 0; k < 8; ++k) it.vals.push_back(std::uint32_t(i * k));
    }
}

template <class Apply>
void refused(const char* where, Buffer& rep, xo::XDeltaCursor& cur, const std::string& d, Apply&& apply) {
    const std::string before(reinterpret_cast<const char*>(rep.raw().get_buffer().data()), rep.raw().get_buffer().size());
    const auto version = cur.version();
    const auto stream = cur.stream();
    host::largest = 0;
    host::track = true;
    const xo::XStatus r = apply(rep, d, cur);
    host::track = false;
    need(!r && r.code() == xo::XErrc::capacity_exceeded,
         std::string(where) + ": not refused with capacity_exceeded (" + (r ? std::string("accepted") : r.error().message) + ")");
    need(host::largest <= (std::size_t(1) << 20),
         std::string(where) + ": allocated " + std::to_string(host::largest) + " bytes before refusing");
    const std::string after(reinterpret_cast<const char*>(rep.raw().get_buffer().data()), rep.raw().get_buffer().size());
    need(after == before && cur.version() == version && cur.stream() == stream,
         std::string(where) + ": the refusal changed the replica or the cursor");
}

// The admit tier: the maximum is raised, the delta applies or (no address
// space) is refused with nothing changed; nothing on the heap is sized for
// the announced payload.
template <class Apply>
void raised(const char* where, Buffer& rep, xo::XDeltaCursor& cur, const std::string& d, std::size_t used, Apply&& apply) {
    const std::string before(reinterpret_cast<const char*>(rep.raw().get_buffer().data()), rep.raw().get_buffer().size());
    const auto version = cur.version();
    const auto stream = cur.stream();
    const auto maximum = rep.maximum_capacity();
    host::largest = 0;
    host::track = true;
    const xo::XStatus r = apply(rep, d, cur);
    host::track = false;
    need(host::largest <= (std::size_t(1) << 20),
         std::string(where) + ": allocated " + std::to_string(host::largest) + " bytes for the announced payload");
    if (r) {
        need(rep.maximum_capacity() >= used && rep.raw().arena()->used_end == used,
             std::string(where) + ": accepted without the announced size");
        return;
    }
    need(r.code() == xo::XErrc::capacity_exceeded || r.code() == xo::XErrc::out_of_storage,
         std::string(where) + ": refused with " + r.error().message);
    const std::string after(reinterpret_cast<const char*>(rep.raw().get_buffer().data()), rep.raw().get_buffer().size());
    need(after == before && cur.version() == version && cur.stream() == stream && rep.maximum_capacity() == maximum,
         std::string(where) + ": the refusal changed the replica, the cursor or the maximum");
}

xo::XStatus full(Buffer& rep, const std::string& d, xo::XDeltaCursor& cur) { return rep.raw().try_apply_delta_verified<dc::Root>(d, cur); }
xo::XStatus admit(Buffer& rep, const std::string& d, xo::XDeltaCursor& cur) {
    static xo::XReceiver<xo::XLink::from_server> rx(xo::XUntypedBuffer::maximum_capacity(kReplicaCap));
    return rx.apply_delta<xo::XCheck::admit>(rep, d, cur);
}

// Block frames (a copy baseline), or run frames (a touches baseline).
void run(const char* name, xo::XStatus (*apply)(Buffer&, const std::string&, xo::XDeltaCursor&), bool runs) {
    auto src = Buffer::create(4096, xo::XUntypedBuffer::maximum_capacity(kReplicaCap));
    fill(src.plain_root(), 20);
    xo::XDeltaBaseline base(runs ? xo::XDeltaRecord::touches : xo::XDeltaRecord::copy);
    std::string key;
    (void)src.save_delta_into(key, base);

    const bool admits = apply == &admit;
    // A key delta: refused before the buffer is reinitialised.
    {
        Buffer rep{xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kReplicaCap))};
        xo::XDeltaCursor cur;
        if (admits) raised((std::string(name) + " key").c_str(), rep, cur, announce(key, kHuge), kHuge, apply);
        else refused((std::string(name) + " key").c_str(), rep, cur, announce(key, kHuge), apply);
        xo::XDeltaCursor again;
        need(bool(apply(rep, key, admits ? again : cur)), std::string(name) + ": the good key delta after the refusal");
    }
    // A delta after the key delta, as a payload growing past the capacity.
    {
        Buffer rep{xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kReplicaCap))};
        xo::XDeltaCursor cur;
        need(bool(apply(rep, key, cur)), std::string(name) + ": key delta");
        src.plain_root().epoch += 1;
        src.plain_root().items[3].vals.push_back(7);
        src.touch(src.plain_root().epoch);
        src.touch(src.plain_root().items[3].vals);
        std::string d;
        (void)src.save_delta_into(d, base);
        need((std::uint8_t(d[3]) & kFlagRuns) == (runs ? kFlagRuns : 0), std::string(name) + ": unexpected frame");
        for (std::size_t used : {kHuge, kReplicaCap + 4096, std::size_t(0x7ffffff8)}) {
            const std::string where = std::string(name) + " delta used " + std::to_string(used);
            if (!admits) {
                refused(where.c_str(), rep, cur, announce(d, used), apply);
                continue;
            }
            Buffer one{xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kReplicaCap))};
            xo::XDeltaCursor one_cur;
            need(bool(apply(one, key, one_cur)), where + ": key delta");
            raised(where.c_str(), one, one_cur, announce(d, used), used, apply);
        }
        need(bool(apply(rep, d, cur)), std::string(name) + ": the good delta after the refusals");
        need(rep.plain_root().items[3].vals.size() == src.plain_root().items[3].vals.size(), std::string(name) + ": replica differs");
        base.reset();
        key.clear();
        (void)src.save_delta_into(key, base);
    }
}

// The full check of the changed parts keeps a map of the containers. The
// delta gives `longer` items a name that no longer fits inline (a new block)
// and adds `added` items that own blocks, so the map grows before the delta is
// accepted and after.
struct Outcomes {
    int refused = 0, whole = 0, in_place = 0;
};
void failed_allocations(int items, int longer, int added, Outcomes& seen) {
    const std::string which = std::to_string(items) + " items, " + std::to_string(longer) + " longer, " +
                              std::to_string(added) + " added, allocation ";
    auto src = Buffer::create(4096, xo::XUntypedBuffer::maximum_capacity(kReplicaCap));
    auto& all = src.plain_root().items;
    all.reserve(std::uint32_t(items + added));
    for (int i = 0; i < items; ++i) all.emplace_back().name = "short";
    xo::XDeltaBaseline base(xo::XDeltaRecord::copy);
    std::string key, d;
    (void)src.save_delta_into(key, base);
    for (int i = 0; i < longer; ++i) all[std::uint32_t(i)].name = "a name that no longer fits inline";
    fill(src.plain_root(), added);
    (void)src.save_delta_into(d, base);
    const std::string want = src.save_compact();
    const auto bytes_of = [](Buffer& b) {
        return std::string(reinterpret_cast<const char*>(b.raw().get_buffer().data()), b.raw().get_buffer().size());
    };
    // The storage may have grown before the refusal (a big-endian replica
    // grows before the conversion allocates): the new bytes are zero.
    const auto same = [](const std::string& now, const std::string& before) {
        return now.compare(0, before.size(), before) == 0 && now.find_first_not_of('\0', before.size()) == std::string::npos;
    };
    for (int n = 1;; ++n) {
        const std::string where = which + std::to_string(n) + " refused";
        Buffer rep{xo::XUntypedBuffer(4096, xo::XUntypedBuffer::maximum_capacity(kReplicaCap))};
        xo::XDeltaCursor cur;
        cur.release_scratch();  // (the thread's too: each round allocates the same)
        need(bool(full(rep, key, cur)), where + ": key delta");
        const std::string before = bytes_of(rep);
        host::fail_at = n;
        const xo::XStatus r = full(rep, d, cur);
        const bool all_served = host::fail_at > 0;
        host::fail_at = 0;
        const auto check = cur.last_check();
        if (r) {
            need(rep.save_compact() == want, where + ": accepted, and the replica differs");
        } else {
            need(r.code() == xo::XErrc::host_allocation_failed, where + ": " + r.error().message);
            need(same(bytes_of(rep), before), where + ": the replica changed");
            if (cur.empty()) need(bool(full(rep, key, cur)), where + ": the key delta again");
            need(bool(full(rep, d, cur)) && rep.save_compact() == want, where + ": the delta again");
        }
        if (all_served) {
            need(bool(r), which + "none refused: the delta");
            seen.in_place += check == xo::XDeltaCheck::in_place;
            return;
        }
        ++(r ? seen.whole : seen.refused);
    }
}
} // namespace

int main() {
    run("full", &full, false);
    run("admit", &admit, false);
    run("full runs", &full, true);
    run("admit runs", &admit, true);
    Outcomes seen;
    int rounds = 0;
    for (int items = 1; items <= 24; ++items)
        for (const int added : {0, 1, 5}) {
            failed_allocations(items, (items + 1) / 2, added, seen);
            ++rounds;
        }
    // (A big-endian replica is always checked whole.)
    need(seen.in_place == (XBUFFER_DETAIL_BIG_ENDIAN ? 0 : rounds) && (XBUFFER_DETAIL_BIG_ENDIAN || seen.whole > 0) &&
             seen.refused > 0,
         "refused allocations: a kind of outcome is missing");
    if (failures) return 1;
    std::cout << "test_delta_capacity: all checks passed\n";
    return 0;
}
