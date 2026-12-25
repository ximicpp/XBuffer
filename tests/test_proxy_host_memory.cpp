// Proxy writes when the host has no memory for them (docs/USER_GUIDE.md
// sections 3.5 and 6).
//
// A proxy of a map's value keeps its key, and a batch whose source lies in the
// buffer copies that first. Every case below runs once as it is, which gives
// the content it makes, and then once for each host allocation it makes, which
// is refused: the program goes on, the buffer (or the transaction) reports
// host_allocation_failed, the content is what it was, and after clear_error()
// the same write works. Each case runs by itself, in a buffer that records
// what it touches, and in a transaction.
//
// Then: how many allocations a write by key makes (none up to 31 characters,
// one for more), and that every copy of such a proxy finds its value while and
// after the others live.
//
// Built with and without exceptions (tests/CMakeLists.txt): a refused plain
// `new` throws in the one, which ends the program inside a noexcept write, and
// ends the test in the other.
#undef NDEBUG
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "experimental/xbuffer_hash_map.hpp"
#include "contrib/delta/xbuffer_delta.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xo = xbuffer;

namespace {
const char* g_case = "setup";
long g_allocations = 0;   // since it was set to zero
long g_refuse = -1;       // the allocation that is refused, counted from 0 (-1: none)
bool g_refused = false;

bool refuse() noexcept {
    ++g_allocations;
    if (g_refuse < 0 || g_refuse-- != 0) return false;
    return g_refused = true;
}
[[noreturn]] void ended() {
    std::fprintf(stderr, "test_proxy_host_memory FAILED: %s: no host memory ends the program\n", g_case);
    std::_Exit(1);
}
} // namespace

void* operator new(std::size_t bytes) {
    void* const p = refuse() ? nullptr : std::malloc(bytes ? bytes : 1);
    if (p) return p;
#if XBUFFER_NO_EXCEPTIONS
    ended();
#else
    throw std::bad_alloc();
#endif
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    return refuse() ? nullptr : std::malloc(bytes ? bytes : 1);
}
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept {
    return refuse() ? nullptr : std::malloc(bytes ? bytes : 1);
}
void* operator new(std::size_t bytes, std::align_val_t align, const std::nothrow_t&) noexcept {
    return refuse() ? nullptr : ::operator new(bytes, align);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace host_memory_test {
struct Item {
    std::uint32_t id{};
    xo::XString name;
};
struct Root {
    xo::XString a;
    xo::XString b;
    xo::XVector<xo::XString> list;
    xo::XVector<Item> records;
    xo::XVector<std::int32_t> nums;
    xo::XVector<std::int32_t> more_nums;
    xo::XVector<bool> flags;
    xo::XSet<xo::XString> names;
    xo::XSet<std::int32_t> ids;
    xo::XMap<xo::XString, std::int32_t> by_name;
    xo::XMap<xo::XString, xo::XString> texts;
    xo::XMap<xo::XString, Item> items;
    xo::XMap<std::int32_t, std::int32_t> scores;
    xo::XMap<std::int32_t, std::int32_t> more_scores;
    xo::XHashMap<xo::XString, std::int32_t> hashed;
};
} // namespace host_memory_test

XBUFFER_RECORD(host_memory_test::Item, id, name)
XBUFFER_RECORD(host_memory_test::Root, a, b, list, records, nums, more_nums, flags, names, ids, by_name, texts, items, scores,
               more_scores, hashed)
XBUFFER_REGISTER_SCHEMA_NAME(host_memory_test::Root, "test.proxy_host_memory.Root")

namespace {
using namespace host_memory_test;
using Buffer = xo::XBuffer<Root>;
using Ref = xo::XRef<Root>;
int g_failures = 0;
int g_writes = 0;   // that were refused an allocation

void check(bool ok, const char* what) {
    if (ok) return;
    ++g_failures;
    std::fprintf(stderr, "test_proxy_host_memory FAILED: %s: %s\n", g_case, what);
}

constexpr std::string_view kThere = "a key that is in every map, longer than a proxy keeps in place";
constexpr std::string_view kNew = "a key that is in no map, longer than a proxy keeps in place too";
constexpr std::string_view kText = "a text that takes a block of its own, in the buffer and outside of it, whatever "
                                   "the length of a string that is kept in place may be on this host";

Buffer filled() {
    Buffer b = Buffer::create(256, xo::maximum_capacity(1 << 20));
    auto r = b.root();
    r.b() = kText;
    r.list().push_back("x");
    r.list().push_back(kText);
    r.records().emplace_back().id() = 1;
    r.records().emplace_back().name() = kText;
    for (std::int32_t i = 0; i < 100; ++i) {
        r.more_nums().push_back(i);
        r.more_scores().try_emplace(i, 2 * i);
    }
    r.nums().push_back(5);
    r.flags() = {true, false, true, true, false};
    r.ids().insert(3);
    r.scores().try_emplace(50, 1);
    r.names().insert(kThere);
    r.by_name()[kThere] = 7;
    r.texts()[kThere] = "old";
    r.items()[kThere].id() = 3;
    r.hashed()[kThere] = 7;
    check(b.ok(), "setup");
    return b;
}
std::string content(Buffer& b) { return b.save_compact(); }

struct Case {
    const char* name;
    void (*write)(Ref r);
};
const Case kCases[] = {
    {"string = a string proxy", [](Ref r) { r.a() = r.b(); }},
    {"string = an element", [](Ref r) { r.a() = r.list()[1]; }},
    {"string = a map's key", [](Ref r) { r.a() = r.by_name().entry(0).key(); }},
    {"string = text", [](Ref r) { r.a() = kText; }},
    {"map[new key] = v", [](Ref r) { r.by_name()[kNew] = 1; }},
    {"map[key] = v", [](Ref r) { r.by_name()[kThere] = 1; }},
    {"map[a string proxy] = v", [](Ref r) { r.by_name()[r.b()] = 1; }},
    {"a named proxy of map[key]", [](Ref r) {
        auto item = r.items()[kThere];
        item.id() = 1;
        item.name() = kText;
    }},
    {"map[key].name() = text", [](Ref r) { r.items()[kThere].name() = kText; }},
    {"map.find(key) = v", [](Ref r) { r.by_name().find(kThere) = 1; }},
    {"map.try_emplace(new key, text)", [](Ref r) { (void)r.texts().try_emplace(kNew, kText); }},
    {"map.insert_or_assign(new key, text)", [](Ref r) { (void)r.texts().insert_or_assign(kNew, kText); }},
    {"map.insert_or_assign(key, text)", [](Ref r) { (void)r.texts().insert_or_assign(kThere, kText); }},
    {"map.erase(key)", [](Ref r) { (void)r.by_name().erase(kThere); }},
    {"hash map[new key] = v", [](Ref r) { r.hashed()[kNew] = 1; }},
    {"hash map[key] = v", [](Ref r) { r.hashed()[kThere] = 1; }},
    {"hash map.find(key) = v", [](Ref r) { r.hashed().find(kThere) = 1; }},
    {"hash map.insert_or_assign(new key, v)", [](Ref r) { (void)r.hashed().insert_or_assign(kNew, 1); }},
    {"hash map.erase(key)", [](Ref r) { (void)r.hashed().erase(kThere); }},
    {"set.insert(text)", [](Ref r) { (void)r.names().insert(kText); }},
    {"vector.push_back(text)", [](Ref r) { (void)r.list().push_back(kText); }},
    {"vector.push_back(a string proxy)", [](Ref r) { (void)r.list().push_back(r.b()); }},
    {"vector.erase", [](Ref r) { r.list().erase(0u); }},
    {"vector = a vector proxy", [](Ref r) { r.nums() = r.more_nums(); }},
    {"record = a record proxy", [](Ref r) { r.records()[0] = r.records()[1]; }},
    // Sources in the buffer itself.
    {"vector.append(its own elements)", [](Ref r) {
        const auto& own = *static_cast<const Ref&>(r).more_nums().get_ptr();
        (void)r.more_nums().append(std::span<const std::int32_t>(own.data(), own.size()));
    }},
    {"vector<bool>.assign(values of its own)", [](Ref r) {
        const auto& own = *static_cast<const Ref&>(r).flags().get_ptr();
        (void)r.flags().assign(std::span<const bool>(own.data() + 1, 3));
    }},
    {"vector<bool>.append(its own values)", [](Ref r) {
        const auto& own = *static_cast<const Ref&>(r).flags().get_ptr();
        (void)r.flags().append(std::span<const bool>(own.data(), own.size()));
    }},
    {"set.insert(elements of a vector)", [](Ref r) {
        const auto& own = *static_cast<const Ref&>(r).more_nums().get_ptr();
        (void)r.ids().insert(std::span<const std::int32_t>(own.data(), own.size()));
    }},
    {"map.insert(entries of another map)", [](Ref r) {
        const auto& own = *static_cast<const Ref&>(r).more_scores().get_ptr();
        (void)r.scores().insert(std::span<const xo::XKeyValue<std::int32_t, std::int32_t>>(own.data(), own.size()));
    }},
};

enum class Run { plain, tracked, transaction };

// The write, with allocation `refused` refused: whether one was.
bool run(const Case& c, Run how, long refused, const std::string& made) {
    Buffer b = filled();
    xo::XDeltaBaseline baseline{xo::XDeltaRecord::touches};
    if (how == Run::tracked)
        for (int i = 0; i < 2; ++i) check(xo::try_save_delta<Root>(b.raw(), baseline).has_value(), "the first deltas");
    const std::string before = content(b);
    g_refused = false;
    g_refuse = refused;
    if (how == Run::transaction) {
        const xo::XStatus status = b.transact([&](Ref r) { c.write(r); });
        g_refuse = -1;
        check(status.has_value() != g_refused, "the transaction's result");
        check(!g_refused || status.code() == xo::XErrc::host_allocation_failed, "the transaction's failure");
    } else {
        c.write(b.root());
        g_refuse = -1;
        check(b.ok() != g_refused, "ok()");
        check(!g_refused || b.error() == xo::XErrc::host_allocation_failed, "error()");
        b.clear_error();
    }
    const bool failed = g_refused;
    if (failed) {
        check(content(b) == before, "a refused write changed the content");
        c.write(b.root());
        check(b.ok(), "the write after clear_error()");
    }
    check(content(b) == made, "the content");
    return failed;
}

void refused_writes() {
    for (const Case& c : kCases) {
        g_case = c.name;
        Buffer b = filled();
        const std::string before = content(b);
        c.write(b.root());
        check(b.ok(), "as it is");
        const std::string made = content(b);
        check(made != before, "the write does nothing");
        for (const Run how : {Run::plain, Run::tracked, Run::transaction}) {
            long refused = 0;
            while (run(c, how, refused, made)) ++refused, ++g_writes;
        }
    }
}

void allocations_by_key_length() {
    g_case = "allocations by key length";
    Buffer b = Buffer::create(4096, xo::maximum_capacity(1 << 20));
    auto r = b.root();
    for (std::size_t length = 0; length < 80; ++length) {
        const std::string key(length, 'k');
        const long most = length > 31 ? 1 : 0;
        const auto one = [&](auto&& write) {
            g_allocations = 0;
            write();
            check(g_allocations <= most, "more than one allocation, or one for a short key");
        };
        one([&] { r.items()[key].id() = std::uint32_t(length); });   // new
        one([&] { r.items()[key].id() += 1; });
        one([&] { r.items().find(key).id() += 1; });
        one([&] {
            auto item = r.items()[key];
            item.id() += 1;
            item.name() = "";
        });
        one([&] { r.hashed()[key] += 1; });
        one([&] { r.hashed().find(key) += 1; });
        check(b.ok() && r.items().size() == length + 1 && r.items().find(key).id() == std::uint32_t(length + 3) &&
                  r.hashed().find(key) == 2,
              "the values");
    }
}

// Copies of a proxy share a long key: each finds the value, in any order of
// their ends, also after the buffer moved and the entry has another place.
void copies() {
    g_case = "copies";
    using ItemRef = decltype(std::declval<Ref&>().items()[kThere]);
    Buffer b = Buffer::create(256, xo::maximum_capacity(1 << 20));
    auto r = b.root();
    std::vector<ItemRef> kept;
    const std::string_view keys[] = {"", "k", "sixteen characte", "thirty-one characters, the most", kThere, kNew};
    static_assert(std::string_view("thirty-one characters, the most").size() == 31);
    for (const auto key : keys) {
        std::optional<ItemRef> first(r.items()[key]);
        first->id() = std::uint32_t(key.size() + 1);
        kept.push_back(*first);
        ItemRef second = *first;
        first.reset();
        auto id = second.id();
        second.rebind(r.items()[kNew]);
        check(id == std::uint32_t(key.size() + 1), "a member's proxy outlives the record's");
        kept.push_back(std::move(second));
        kept.back().rebind(kept[kept.size() - 2]);
        kept.back().rebind(kept.back());
    }
    for (std::uint32_t i = 0; i < 300; ++i) r.items()[std::to_string(i)].name() = kText;   // moves everything
    for (std::size_t i = 0; i < kept.size(); ++i) {
        const auto key = keys[i / 2];
        check(kept[i].valid() && kept[i].id() == std::uint32_t(key.size() + 1), "a kept proxy");
        kept[i].name() = key;
    }
    check(b.ok() && r.items().size() == 306 && r.items()[kThere].name() == kThere, "after the copies");
    check(r.items().erase(kThere) && !kept[8].valid() && kept[6].valid(), "an erased key");
}
} // namespace

int main() {
#if !XBUFFER_NO_EXCEPTIONS
    std::set_terminate([] { ended(); });
#endif
    // A thread's first transaction registers the end of its log with the C
    // library. Android's takes the memory for that from the program's own
    // `new` when linked statically, and ends the program without it.
    (void)filled().transact([](Ref) {});
    refused_writes();
    allocations_by_key_length();
    copies();
    if (g_failures != 0) return 1;
    std::printf("test_proxy_host_memory: ok, %d writes were refused an allocation\n", g_writes);
    return 0;
}
