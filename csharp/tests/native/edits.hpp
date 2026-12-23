#ifndef XBUFFER_CSHARP_TESTS_EDITS_HPP
#define XBUFFER_CSHARP_TESTS_EDITS_HPP

// The same random change through the C++ proxies and through the C interface.
// The images are the same before it, so both sides share every offset; they
// must be the same after it.

#include "tables.hpp"
#include "../../../xbuffer_receiver.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>

namespace edits {

using namespace xbuffer;
using Rng = std::mt19937;

inline int step = 0;
inline int refusals = 0;        // changes that found no room
inline const char* what = "";   // the last change made, for a failure's message
inline std::uint32_t what_head = 0, what_index = 0;
inline void doing(const char* change, std::uint32_t head, std::uint32_t index = 0) {
    what = change;
    what_head = head;
    what_index = index;
}

#define CHECK(cond)                                                                                     \
    do {                                                                                                \
        if (!(cond)) {                                                                                  \
            std::fprintf(stderr, "FAIL %s:%d step %d: %s (after %s %u, %u)\n", __FILE__, __LINE__,          \
                         ::edits::step, #cond, ::edits::what, ::edits::what_head, ::edits::what_index); \
            std::exit(1);                                                                               \
        }                                                                                               \
    } while (0)

inline std::string_view image_at(const void* at) {
    std::uint32_t used = 0;
    if (at) std::memcpy(&used, static_cast<const char*>(at) + offsetof(XWireHeader, used_bytes), sizeof(used));
    return {static_cast<const char*>(at), used};
}

// One message in an XBuffer<T> and in a buffer of the C interface.
template <class T>
struct Both {
    XBuffer<T> cpp;
    XCtl* c;

    explicit Both(std::uint32_t maximum)
        : cpp(XBuffer<T>::create((std::min)(4096u, maximum), maximum_capacity(maximum))),
          c(xc_new(&tables::table_of<T>(), detail::wire_schema_hash<T>(), detail::wire_root_type_id<T>(), maximum)) {
        CHECK(c && xc_reset(c) == 0);
        CHECK(same());
    }
    Both(const Both&) = delete;
    ~Both() { xc_free(c); }

    char* base() { return const_cast<char*>(static_cast<const char*>(cpp.raw().get_address())); }
    std::string_view image() { return image_at(base()); }
    bool same() {
        const std::string_view mine = image(), theirs = image_at(c->image);
        if (mine == theirs) return true;
        std::size_t at = 0;
        while (at < mine.size() && at < theirs.size() && mine[at] == theirs[at]) ++at;
        std::fprintf(stderr, "the images differ from byte %zu on; C++ has %zu bytes, C# %zu\n", at, mine.size(), theirs.size());
        return false;
    }
    std::uint32_t offset(const void* p) { return std::uint32_t(static_cast<const char*>(p) - base()); }

    // Both did it, or both failed for the same reason.
    bool agree(bool cpp_done, std::uint32_t result) {
        CHECK(cpp_done == (cpp.raw().error() == XErrc::ok));
        CHECK(cpp_done == (result != XC_FAILED));
        if (!cpp_done) CHECK(std::uint32_t(cpp.raw().error()) == c->error);
        refusals += !cpp_done;
        cpp.raw().clear_error();
        return cpp_done;
    }
    void write(std::uint32_t at, const void* bytes, std::size_t size) {
        std::memcpy(base() + at, bytes, size);
        std::memcpy(c->image + at, bytes, size);
    }

    // Views of elements with an `id` of their own, made as C# makes them.
    struct View {
        std::uint32_t offset, version, id;
    };
    std::vector<View> views;
    std::uint32_t last_id = 0;
    void name(std::uint32_t at, std::uint32_t id_at) {
        const std::uint32_t id = ++last_id;
        write(at + id_at, &id, sizeof(id));
        if (views.size() < 200) views.push_back({at, c->version, id});
        else views[id % views.size()] = {at, c->version, id};
    }
};

inline std::string text(Rng& rng) {
    static const std::size_t longest[] = {4, 10, 11, 16, 40, 300};
    std::string s(rng() % (longest[rng() % 6] + 1), ' ');
    for (char& c : s) c = char('a' + rng() % 26);
    return s;
}
inline std::string short_text(Rng& rng) {
    std::string s = text(rng).substr(0, 2);
    if (!s.empty() && rng() % 4 == 0) s += "-longer than the head";
    return s;
}

// Any valid value of a type without containers.
template <class T>
void any_value(T& value, Rng& rng);
template <class T, std::size_t... I>
void any_members(char* at, Rng& rng, std::index_sequence<I...>) {
    (any_value(*reinterpret_cast<typename schema::member_t<T, I>::type*>(at + schema::member_t<T, I>::offset), rng), ...);
}
template <class First, class... Rest>
void any_alternative(XVariant<First, Rest...>& value, Rng& rng) {
    any_value(value.template emplace<First>(), rng);
}
template <class T>
void any_value(T& value, Rng& rng) {
    if constexpr (std::is_same_v<T, bool>) value = rng() % 2 != 0;
    else if constexpr (std::is_floating_point_v<T>) value = T(std::int32_t(rng())) / 8;
    else if constexpr (std::is_integral_v<T> || std::is_enum_v<T> || std::is_same_v<T, std::byte>) value = T(rng());
    else if constexpr (std::is_array_v<T> || detail::schema_names::is_std_array<T>::value) for (auto& v : value) any_value(v, rng);
    else if constexpr (detail::is_xoptional_v<T>) {
        if (rng() % 2) any_value(value.emplace(), rng);
        else value.reset();
    } else if constexpr (detail::is_xvariant_v<T>) {
        if (rng() % 4 == 0) value.reset();
        else any_alternative(value, rng);
    } else if constexpr (!detail::is_spare_v<T>) {
        any_members<T>(reinterpret_cast<char*>(&value), rng, std::make_index_sequence<schema::member_count_v<T>>{});
    }
}
// Of a key: few different ones, so that some are there already.
template <class K>
K any_key(Rng& rng) {
    if constexpr (std::is_enum_v<K>) return K(any_key<std::underlying_type_t<K>>(rng));
    else if constexpr (std::is_floating_point_v<K>) return K(std::int32_t(rng() % 64) - 32) / 4;
    else return K(rng() % 64 - (std::is_signed_v<K> ? 32u : 0u));
}

template <class T>
constexpr bool plain = std::is_trivially_copyable_v<T>;
template <class T>
concept named = requires(T& t) { { t.id } -> std::same_as<std::uint32_t&>; };

// The new element at `at` gets an id of its own.
template <class E, class T>
void name(Both<T>& b, std::uint32_t at) {
    if constexpr (named<E> && !plain<E>) b.name(at, std::uint32_t(offsetof(E, id)));
}

template <class T, class R>
void change(Both<T>& b, R ref, Rng& rng);

template <class V, class T, class R>
void change_vector(Both<T>& b, R ref, Rng& rng) {
    using E = typename V::value_type;
    const XType& type = tables::table_of<V>();
    const std::uint32_t head = b.offset(ref.get_ptr()), count = ref.size();
    const auto pick = rng() % 32;
    if (count != 0 && pick >= 14) {
        if constexpr (plain<E>) {
            E value{};
            any_value(value, rng);
            b.write(b.offset(&ref.get_ptr()->operator[](rng() % count)), &value, sizeof(E));
            return;
        } else {
            return change(b, ref[rng() % count], rng);
        }
    }
    if (pick < 9 || count == 0) {
        const bool end = count == 0 || rng() % 4 != 0;
        const std::uint32_t index = end ? count : rng() % count;
        doing("XVector insert", head, index);
        bool done;
        if (end) done = ref.emplace_back().valid();
        else done = ref.insert(index, E{});
        const std::uint32_t at = xc_open(b.c, &type, head, index);
        if (!b.agree(done, at)) return;
        CHECK(b.offset(&ref.get_ptr()->operator[](index)) == at);
        CHECK(b.same());
        name<E>(b, at);
        if constexpr (plain<E>) {
            E value{};
            any_value(value, rng);
            b.write(at, &value, sizeof(E));
        }
        return;
    }
    if (pick < 12) {
        const std::uint32_t index = rng() % count;
        doing("XVector erase", head, index);
        CHECK(b.agree(ref.erase(index), xc_remove(b.c, &type, head, index)));
        return;
    }
    switch (rng() % 8) {
        case 0:
            doing("XVector clear", head);
            ref.clear();
            CHECK(b.agree(true, xc_clear(b.c, &type, head)));
            break;
        case 1:
        case 2: {
            const std::uint32_t wanted = rng() % (count * 2 + 8);
            doing("XVector reserve", head, wanted);
            const bool done = ref.reserve(wanted);
            (void)b.agree(done, xc_reserve(b.c, &type, head, wanted));
            break;
        }
        default:
            // (The proxy of an XVector<bool> has no assign that compiles.)
            if constexpr (plain<E> && !std::is_same_v<E, bool>) {
                // From outside, or a part of this vector.
                const std::uint32_t fresh = rng() % (count * 2 + 8), first = rng() % count;
                const bool inside = rng() % 4 == 0;
                const auto values = std::make_unique<E[]>(fresh + 1u);
                for (std::uint32_t i = 0; i < fresh; ++i) any_value(values[i], rng);
                const E* const mine = inside ? ref.get_ptr()->data() + first : values.get();
                const void* const theirs = inside ? static_cast<const void*>(b.c->image + b.offset(mine)) : mine;
                const std::uint32_t n = inside ? count - first : fresh;
                doing(inside ? "XVector assign from itself" : "XVector assign", head, n);
                const bool done = ref.assign(std::span<const E>(mine, n));
                (void)b.agree(done, xc_assign(b.c, &type, head, theirs, n));
            }
    }
}

template <class S, class T, class R>
void change_keyed(Both<T>& b, R ref, Rng& rng) {
    constexpr bool map = detail::is_fixed_flat_map_v<S>;
    using E = typename S::value_type;
    using K = typename S::key_type;
    const XType& type = tables::table_of<S>();
    const std::uint32_t head = b.offset(ref.get_ptr()), count = ref.size();
    const auto pick = rng() % 32;
    if (count != 0 && pick >= 16) {
        if constexpr (map) {
            using V = typename S::mapped_type;
            const std::uint32_t i = rng() % count;
            if constexpr (plain<V>) {
                V value{};
                any_value(value, rng);
                b.write(b.offset(&(ref.get_ptr()->begin() + std::ptrdiff_t(i))->second), &value, sizeof(V));
            } else {
                if constexpr (std::is_same_v<K, XString>) {
                    const std::string key((ref.get_ptr()->begin() + std::ptrdiff_t(i))->first.view());
                    change(b, ref[key], rng);
                } else {
                    change(b, ref[(ref.get_ptr()->begin() + std::ptrdiff_t(i))->first], rng);
                }
            }
            return;
        }
    }
    if (rng() % 256 == 0) {
        doing("map clear", head);
        ref.clear();
        CHECK(b.agree(true, xc_clear(b.c, &type, head)));
        return;
    }
    const auto key = [&] {
        if constexpr (std::is_same_v<K, XString>) return short_text(rng);
        else return any_key<K>(rng);
    }();
    const auto key_of = [&](const E& e) -> const K& {
        if constexpr (map) return e.first;
        else return e;
    };
    const auto as_view = [](const K& k) {
        if constexpr (std::is_same_v<K, XString>) return k.view();
        else return k;
    };
    const auto index_of = [&](std::uint32_t& index) {
        const auto& s = *ref.get_ptr();
        for (index = 0; index < s.size(); ++index) {
            const K& k = key_of(*(s.begin() + std::ptrdiff_t(index)));
            if (!(as_view(k) < decltype(as_view(k))(key))) return as_view(k) == decltype(as_view(k))(key);
        }
        return false;
    };
    std::uint32_t index = 0;
    const bool found = index_of(index);
    doing(pick >= 10 ? "map erase" : "map insert", head, index);
    if (pick >= 10) {
        CHECK(ref.erase(key) == found);
        if (found) CHECK(xc_remove(b.c, &type, head, index) == 0);
        return;
    }
    if (found) return;
    bool done;
    if constexpr (map) done = ref[key].valid();
    else done = ref.insert(key);
    std::uint32_t at;
    if constexpr (std::is_same_v<K, XString>) {
        at = xc_open_text(b.c, &type, head, index, key.data(), std::uint32_t(key.size()));
    } else {
        at = xc_open(b.c, &type, head, index);
        if (at != XC_FAILED) std::memcpy(b.c->image + at, &key, sizeof(key));
    }
    if (!b.agree(done, at)) return;
    CHECK(b.offset(&*(ref.get_ptr()->begin() + std::ptrdiff_t(index))) == at);
    CHECK(b.same());
    if constexpr (map) name<typename S::mapped_type>(b, at + std::uint32_t(offsetof(E, second)));
}

template <class T, class R>
void change(Both<T>& b, R ref, Rng& rng) {
    using V = typename R::value_type;
    if constexpr (plain<V>) {
        V value{};
        any_value(value, rng);
        b.write(b.offset(ref.get_ptr()), &value, sizeof(V));
    } else if constexpr (std::is_same_v<V, XString>) {
        const std::string value = text(rng);
        const std::uint32_t head = b.offset(ref.get_ptr());
        doing("XString assign", head, std::uint32_t(value.size()));
        const bool done = ref.assign(value);
        (void)b.agree(done, xc_set_text(b.c, head, value.data(), std::uint32_t(value.size())));
    } else if constexpr (detail::is_fixed_flat_map_v<V> || detail::is_fixed_flat_set_v<V>) {
        change_keyed<V>(b, ref, rng);
    } else if constexpr (detail::is_fixed_vector_v<V>) {
        change_vector<V>(b, ref, rng);
    } else if constexpr (detail::is_xoptional_v<V>) {
        // XOptionalOf: Emplace, Reset, Value. (A view of the value names its
        // place, as one of a member does: it finds the next value there.)
        using H = typename V::value_type;
        const std::uint32_t head = b.offset(ref.get_ptr()), value = head + std::uint32_t(alignof(H));
        if (ref.has_value() && rng() % 8 != 0) return change(b, ref.value(), rng);
        const bool empty = rng() % 4 == 0;
        doing(empty ? "XOptional reset" : "XOptional emplace", head);
        if (empty) ref.reset();
        else ref.emplace();
        CHECK(xc_destroy(b.c, &tables::table_of<H>(), value) == 0);
        b.c->image[head] = empty ? 0 : 1;
    } else if constexpr (detail::schema_names::is_std_array<V>::value) {
        change(b, ref[rng() % std::tuple_size_v<V>], rng);
    } else if constexpr (std::is_array_v<V>) {
        change(b, ref[rng() % std::extent_v<V>], rng);
    } else {
        // A member; more often one that holds containers.
        constexpr std::size_t count = schema::member_count_v<V>;
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            constexpr bool holds[] = {!plain<typename schema::member_t<V, I>::type>...};
            std::size_t which = rng() % count;
            while (!holds[which] && rng() % 16 != 0) which = rng() % count;
            const auto one = [&]<std::size_t N>(std::integral_constant<std::size_t, N>) {
                using M = std::remove_cv_t<typename schema::member_t<V, N>::type>;
                if (N != which) return;
                if constexpr (plain<M>) {
                    if constexpr (requires { requires named<V>; } && schema::member_t<V, N>::offset == 0) return;   // its id
                    std::remove_cv_t<M> value{};
                    any_value(value, rng);
                    b.write(b.offset(ref.get_ptr()) + std::uint32_t(schema::member_t<V, N>::offset), &value, sizeof(M));
                } else {
                    change(b, ref.template member<N>(), rng);
                }
            };
            (one(std::integral_constant<std::size_t, I>{}), ...);
        }(std::make_index_sequence<count>{});
    }
}

// f(object, id) for every element that change() has named.
template <class V, class F>
void each_named(const V& value, F&& f) {
    if constexpr (plain<V> || std::is_same_v<V, XString>) {
        return;
    } else if constexpr (detail::is_fixed_flat_map_v<V>) {
        for (const auto& e : value) each_named(e.second, f);
    } else if constexpr (detail::is_fixed_flat_set_v<V> || detail::is_fixed_vector_v<V> || std::is_array_v<V> ||
                         detail::schema_names::is_std_array<V>::value) {
        for (const auto& e : value) each_named(e, f);
    } else if constexpr (detail::is_xoptional_v<V>) {
        if (value.has_value()) each_named(*value, f);
    } else {
        if constexpr (named<V>) f(&value, value.id);
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (each_named(*reinterpret_cast<const typename schema::member_t<V, I>::type*>(
                            reinterpret_cast<const char*>(&value) + schema::member_t<V, I>::offset), f), ...);
        }(std::make_index_sequence<schema::member_count_v<V>>{});
    }
}

// Every view finds its element, or that it is gone.
template <class T>
void check_views(Both<T>& b, Rng& rng) {
    std::map<std::uint32_t, std::uint32_t> now;
    each_named(*reinterpret_cast<const T*>(b.base() + XWIRE_PAYLOAD_BEGIN),
               [&](const void* at, std::uint32_t id) { if (id != 0) now[id] = b.offset(at); });
    for (auto& view : b.views) {
        const std::uint32_t at = xc_follow(b.c, view.offset, view.version);
        const auto found = now.find(view.id);
        CHECK(at == (found == now.end() ? XC_REMOVED : found->second));
        std::uint32_t bytes = sizeof(view.id);
        CHECK(xc_follow_run(b.c, view.offset, view.version, &bytes) == at && (at == XC_REMOVED || bytes == sizeof(view.id)));
        if (at != XC_REMOVED && rng() % 4 == 0) view = {at, b.c->version, view.id};
    }
}

} // namespace edits

#endif
