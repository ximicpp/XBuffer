// A buffer whose root type is known only at run time (xbuffer_runtime_root.hpp)
// against XBuffer<T>: its RuntimeType here holds T's own walks, so every
// difference is the run-time path's.
//   - the same random proxy writes, at a small maximum too (relayouts for
//     growth): the same image after each;
//   - the same wires, borrowed or saved with each XWireEmission, and deltas;
//   - each side receives the other's wires and deltas, by reload, by
//     prepare/commit and by apply_delta, admitted and fully checked;
//   - damaged wires and deltas: the same verdict, code, message and content.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include "xbuffer.hpp"
#include "xbuffer_runtime_root.hpp"

using namespace xbuffer;

struct Item {
    std::uint32_t id{};
    XString name;
    XVector<std::int32_t> rolls;
    bool bound{};
};
struct World {
    std::uint64_t tick{};
    XString title;
    XVector<Item> items;
    XMap<XString, Item> by_name;
    XSet<std::int32_t> ids;
    XVector<XVector<std::uint16_t>> grid;
    XString lines[2];
    XOptional<std::int32_t> best;
    std::int32_t last{};
};
XBUFFER_RECORD(Item, id, name, rolls, bound)
XBUFFER_RECORD(World, tick, title, items, by_name, ids, grid, lines, best, last)
XBUFFER_REGISTER_SCHEMA_NAME(World, "test.runtime_root.World");

#define CHECK(cond)                                                                                  \
    do {                                                                                             \
        if (!(cond)) {                                                                               \
            std::fprintf(stderr, "FAIL %s:%d step %d: %s\n", __FILE__, __LINE__, g_step, #cond);     \
            std::exit(1);                                                                            \
        }                                                                                            \
    } while (0)

static int g_step = 0;

template <class T>
static detail::RuntimeType type_of() {
    return {detail::wire_schema_hash<T>(), detail::wire_root_type_id<T>(),
            std::uint32_t(sizeof(detail::root_storage_t<T>)), nullptr,
            [](XBufferCore&, const void* root, detail::WireValidationContext& ctx) -> detail::vstatus {
                return detail::validate_wire_value(*static_cast<const T*>(root), ctx);
            },
            detail::compact_image_ops<T>, detail::root_type_ops<T>.root_spare,
            detail::growth_ops<T>.measure, detail::growth_ops<T>.write};
}

using Bytes = std::span<const std::byte>;
static Bytes bytes_of(const std::string& s) { return std::as_bytes(std::span(s.data(), s.size())); }

struct Pair {
    XBuffer<World> typed;
    std::unique_ptr<detail::RuntimeBuffer> runtime;

    explicit Pair(MaximumCapacity cap = maximum_capacity(1u << 20))
        : typed(XBuffer<World>::create(4096, cap)),
          runtime(std::make_unique<detail::RuntimeBuffer>(type_of<World>(), cap)) {
        CHECK(detail::try_v([&] { return runtime->reset(); }));
    }
    std::string_view image() {
        const char* const base = static_cast<const char*>(typed.raw().get_address());
        std::uint32_t used = 0;
        if (base) std::memcpy(&used, base + offsetof(XWireHeader, used_bytes), sizeof(used));
        return {base, used};
    }
    bool same() {
        return image() == std::string_view(runtime->image(), runtime->used());
    }
};

static std::string text(std::mt19937& rng) {
    const std::size_t n = rng() % 4 == 0 ? rng() % 200 : rng() % 16;
    std::string s(n, ' ');
    for (char& c : s) c = char('a' + rng() % 26);
    return s;
}

static void edit(XRef<World> w, std::uint32_t seed) {
    std::mt19937 rng(seed);
    const auto key = [&] { return text(rng).substr(0, 2); };
    switch (rng() % 16) {
        case 0: w.tick() = rng(); break;
        case 1: w.title() = text(rng); break;
        case 2:
        case 3: {
            auto item = w.items().emplace_back();
            item.id() = rng();
            item.name() = text(rng);
            break;
        }
        case 4: if (w.items().size() != 0) w.items().erase(rng() % w.items().size()); break;
        case 5:
        case 6: if (w.items().size() != 0) w.items()[rng() % w.items().size()].rolls().push_back(int(rng())); break;
        case 7:
        case 8: w.by_name()[key()].name() = text(rng); break;
        case 9: w.by_name().erase(key()); break;
        case 10: w.ids().insert(int(rng() % 500)); break;
        case 11: w.ids().erase(int(rng() % 500)); break;
        case 12: w.grid().emplace_back(); break;
        case 13: if (w.grid().size() != 0) w.grid()[rng() % w.grid().size()].push_back(std::uint16_t(rng())); break;
        case 14: w.lines()[rng() % 2] = text(rng); break;
        case 15: if (rng() % 16 == 0) w.items().clear(); else w.best() = int(rng()); break;
    }
}

static constexpr std::size_t maximum = 1u << 20;
static constexpr XWireEmission emissions[] = {XWireEmission::automatic, XWireEmission::free_runs, XWireEmission::dense};

struct Verdict {
    XErrc code = XErrc::ok;
    std::string message;
    bool operator==(const Verdict&) const = default;
};
template <class R>
static Verdict verdict(const R& result) {
    if (result) return {};
    return {result.error().code, result.error().message};
}

// A wire or delta received by both sides, admitted and checked: the same
// verdict and content.
template <bool Admit>
static void receive_both(Pair& to, const std::string& wire) {
    constexpr XCheck check = Admit ? XCheck::admit : XCheck::full;
    XReceiver<XLink::from_server> rx(maximum_capacity(maximum));
    CHECK(verdict(rx.reload<check>(to.typed, wire)) == verdict(to.runtime->reload<Admit>(bytes_of(wire))));
    CHECK(to.same());
    auto a = rx.prepare<check>(to.typed, wire.size());
    auto b = to.runtime->prepare<Admit>(wire.size());
    CHECK(verdict(a) == verdict(b));
    if (!a) return;
    if (!wire.empty()) {
        std::memcpy(a->data(), wire.data(), wire.size());
        std::memcpy(b->data(), wire.data(), wire.size());
    }
    CHECK(verdict(rx.commit<check>(to.typed, wire.size())) == verdict(to.runtime->commit<Admit>(wire.size())));
    CHECK(to.same());
}

// Random edits on both, their wires and deltas, each received by the other.
static void run_pair(std::uint32_t seed, std::size_t cap, int steps) {
    std::mt19937 rng(seed);
    Pair from(maximum_capacity(cap));
    Pair to;
    XDeltaBaseline typed_base, runtime_base;
    XDeltaCursor typed_cursor, runtime_cursor;
    std::string typed_wire, runtime_scratch, typed_delta, runtime_delta;
    int deltas = 0;
    for (int i = 0; i < steps; ++i) {
        ++g_step;
        const std::uint32_t what = rng();
        edit(from.typed.root(), what);
        edit(from.runtime->ref<World>(), what);
        CHECK(from.typed.error() == from.runtime->error());
        CHECK(from.same());
        from.typed.clear_error();
        from.runtime->clear_error();
        if (rng() % 64 == 0) {
            CHECK(verdict(from.typed.relayout()) == verdict(from.runtime->relayout()));
            CHECK(from.same());
        }
        if (rng() % 256 == 0) {
            (void)from.typed.reset();
            CHECK(detail::try_v([&] { return from.runtime->reset(); }));
            CHECK(from.same());
        }
        if (rng() % 4 == 0) {
            const XWireEmission emission = emissions[rng() % 3];
            const auto borrowed = from.typed.try_borrow_wire(typed_wire, {emission});
            const auto wire = from.runtime->save(runtime_scratch, emission);
            CHECK(verdict(borrowed) == verdict(wire));
            if (!borrowed) continue;
            CHECK(std::string_view(*borrowed) == std::string_view(wire->data(), wire->size()));
            CHECK((borrowed->data() == typed_wire.data()) == (wire->data() == runtime_scratch.data()));
            CHECK(from.same());
            const std::string sent(wire->data(), wire->size());
            if (rng() % 2) receive_both<true>(to, sent);
            else receive_both<false>(to, sent);
            typed_cursor.clear();
            runtime_cursor.clear();
            typed_base.reset();
            runtime_base.reset();
        }
        if (rng() % 2 == 0) {
            const auto a = from.typed.try_save_delta_into(typed_delta, typed_base);
            const auto b = from.runtime->save_delta(runtime_delta, runtime_base);
            CHECK(verdict(a) == verdict(b));
            CHECK(from.same());
            if (!a) continue;   // no room for the free directory
            CHECK(a->key == b->key && a->empty == b->empty && typed_delta.size() == runtime_delta.size());
            // Each baseline names its own stream (bytes 4 to 12).
            if (!a->empty) {
                std::string same = runtime_delta;
                std::memcpy(same.data() + 4, typed_delta.data() + 4, 8);
                CHECK(same == typed_delta);
                XReceiver<XLink::from_server> rx(maximum_capacity(maximum));
                if (rng() % 2) {
                    CHECK(rx.apply_delta<XCheck::admit>(to.typed, runtime_delta, typed_cursor));
                    CHECK(to.runtime->apply_delta<true>(bytes_of(typed_delta), runtime_cursor));
                } else {
                    CHECK(rx.apply_delta<XCheck::full>(to.typed, runtime_delta, typed_cursor));
                    CHECK(to.runtime->apply_delta<false>(bytes_of(typed_delta), runtime_cursor));
                }
                CHECK(to.same());
                CHECK(detail::try_v([&] { return to.runtime->verify_image(); }));
                ++deltas;
            }
        }
    }
    CHECK(deltas > steps / 8);
}

// Damaged wires and deltas: the same verdict, message and content.
static void run_damaged(std::uint32_t seed, int rounds) {
    std::mt19937 rng(seed);
    Pair from, to;
    std::string wire;
    for (int i = 0; i < 200; ++i) {
        const std::uint32_t what = rng();
        edit(from.typed.root(), what);
    }
    XDeltaBaseline base;
    std::string key, delta;
    CHECK(from.typed.try_save_delta_into(key, base));
    for (int i = 0; i < 4; ++i) edit(from.typed.root(), rng());
    CHECK(from.typed.try_save_delta_into(delta, base));
    from.typed.save_verified_into(wire, {XWireEmission::dense});
    const auto damage = [&](std::string bytes) {
        for (std::uint32_t n = 1 + rng() % 3; n != 0; --n) bytes[rng() % bytes.size()] = char(rng());
        if (rng() % 16 == 0) bytes.resize(rng() % bytes.size());
        return bytes;
    };
    XReceiver<XLink::from_server> rx(maximum_capacity(maximum));
    int refused = 0;
    for (int i = 0; i < rounds; ++i) {
        ++g_step;
        receive_both<false>(to, damage(wire));
        XDeltaCursor a, b;
        const std::string bad_key = damage(key);
        CHECK(verdict(rx.apply_delta<XCheck::full>(to.typed, bad_key, a)) ==
              verdict(to.runtime->apply_delta<false>(bytes_of(bad_key), b)));
        CHECK(to.same());
        CHECK(rx.apply_delta<XCheck::full>(to.typed, key, a));
        CHECK(to.runtime->apply_delta<false>(bytes_of(key), b));
        const std::string bad = damage(delta);
        const Verdict typed = verdict(rx.apply_delta<XCheck::full>(to.typed, bad, a));
        CHECK(typed == verdict(to.runtime->apply_delta<false>(bytes_of(bad), b)));
        CHECK(to.same());
        refused += typed.code != XErrc::ok;
    }
    CHECK(refused > rounds / 4);
}

int main() {
    for (std::uint32_t seed = 1; seed <= 6; ++seed) run_pair(seed, maximum, 4000);
    for (std::uint32_t seed = 11; seed <= 14; ++seed) run_pair(seed, 6000 + seed * 100, 4000);
    run_damaged(21, 4000);
    std::printf("runtime root: %d steps ok\n", g_step);
    return 0;
}
