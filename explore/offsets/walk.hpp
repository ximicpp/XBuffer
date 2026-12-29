// The walks over the content of a message, each in the order of the fields: pack() writes it, check() accepts exactly what
// pack() writes, give() frees it, copy() makes it anew in another place.
#pragma once

#include "containers.hpp"

namespace off {

struct Walk {
    // Calls f for every container in a record, also for those in records and arrays that are fields of it.
    template <class R, class F>
    OFF_INLINE static void containers(R& record, F f) {
        using T = std::remove_const_t<R>;
        if constexpr (!Type<T>::holds) {
            return;
        } else if constexpr (Type<T>::kind == Kind::array) {
            for (auto& x : record) {
                containers(x, f);
            }
        } else if constexpr (Type<T>::kind == Kind::record) {
            Fields<T>::each(record, [&](auto& field) OFF_LAMBDA {
                containers(field, f);
                return true;
            });
        } else {
            f(record);
        }
    }
    // The same for a record and its copy.
    template <class T, class F>
    OFF_INLINE static void containers(const T& from, T& to, F f) {
        if constexpr (!Type<T>::holds) {
            return;
        } else if constexpr (Type<T>::kind == Kind::array) {
            for (std::size_t i = 0; i != from.size(); ++i) {
                containers(from[i], to[i], f);
            }
        } else if constexpr (Type<T>::kind == Kind::record) {
            Fields<T>::both(from, to, [&](const auto& a, auto& b) OFF_LAMBDA { containers(a, b, f); });
        } else {
            f(from, to);
        }
    }

    // ------------------------------------------------ pack

    // compact: exact blocks in the order of the fields, nothing dead, one way to write a content. growing: for a message that
    // is changed further; what has grown keeps some room.
    enum class Form { compact, growing };

    // Up to 32 bytes are copied as 32: there are SLACK bytes behind both ends. Then zeros up to the next multiple of 8.
    OFF_INLINE static Bytes put(Bytes out, const std::byte* from, u64 bytes) {
        const u64 all = round_up(bytes);
        if (bytes <= 32 && !OFF_ASAN) {
            std::memcpy(out, from, 32);
        } else {
            std::memcpy(out, from, bytes);
        }
        if (all != bytes) {
            store(out + all - 8, load<u64>((OFF_ASAN ? out : from) + all - 8) & (~u64{0} >> (8 * (all - bytes))));
        }
        return out + all;
    }
    static constexpr u32 kept_room(u32 bytes, u32 capacity) {   // for half as much again, or, from 4 KB on, for as much
        const u64 most = u64{bytes} + (bytes >= 4096 ? bytes : bytes / 2);
        return capacity == bytes || bytes < 64 ? 0
                                               : static_cast<u32>(round_up(std::max<u64>(std::min<u64>(capacity, most), bytes + bytes / 8)));
    }

    template <Form FORM, class T>
    OFF_INLINE static Bytes pack_fields(const Space& space, const T& from, T& to, Bytes out, Bytes start) {
        containers(from, to, [&](const auto& a, auto& b) OFF_LAMBDA { out = pack<FORM>(space, a, b, out, start); });
        return out;
    }
    template <Form FORM>
    OFF_INLINE static Bytes pack(const Space& space, const Text& from, Text& to, Bytes out, Bytes start) {
        return from.in_block() ? pack_text<FORM>(space, from, to, out, start) : out;   // else it came along with its record
    }
    template <Form FORM>
    OFF_NOINLINE static Bytes pack_text(const Space& space, const Text& from, Text& to, Bytes out, Bytes start) {
        const u32 n = from.size;
        const Bytes data = space.data(from);
        if (n <= IN_PLACE) {
            u64 word = n == 0 ? 0 : 2 | n << 2;
            std::memcpy(reinterpret_cast<char*>(&word) + 1, data, n);
            store(&to, word);
            return out;
        }
        u32 room = 0;
        if constexpr (FORM == Form::growing) {
            room = from.roomy() ? kept_room(n, Space::room_of(data).capacity) : 0;
        }
        return put_block<FORM>(data, n, 1, room, to, out, start);
    }
    // The elements of a list or the characters of a text, with room for `room` bytes unless that is 0.
    template <Form FORM>
    OFF_INLINE static Bytes put_block(const std::byte* data, u32 n, u32 stride, u32 room, Handle& to, Bytes out, Bytes start) {
        if (FORM == Form::growing && room != 0) {
            new (out) Room{room / stride, 0};
            out += sizeof(Room);
        }
        to.at = static_cast<u32>(out - start) | (room != 0);
        to.size = n;
        const Bytes end = put(out, data, u64{n} * stride);
        if (FORM == Form::growing && room != 0) {
            std::memset(end, 0, static_cast<std::size_t>(out + room - end));
            return out + room;
        }
        return end;
    }
    template <Form FORM, class T>
    OFF_INLINE static Bytes pack(const Space& space, const List<T>& from, List<T>& to, Bytes out, Bytes start) {
        const u32 n = from.size;
        if (n == 0) {
            store(&to, u64{0});
            return out;
        }
        const T* const data = reinterpret_cast<const T*>(space.data(from));
        u32 room = 0;
        if constexpr (FORM == Form::growing) {
            room = from.roomy() ? kept_room(n * sizeof(T), Space::room_of(space.data(from)).capacity * sizeof(T)) : 0;
        }
        const Bytes end = put_block<FORM>(reinterpret_cast<const std::byte*>(data), n, sizeof(T), room, to, out, start);
        if constexpr (Type<T>::holds) {
            return pack_records<FORM>(space, data, reinterpret_cast<T*>(start + to.block()), n, end, start);
        }
        return end;
    }
    template <Form FORM, class T>
    OFF_NOINLINE static Bytes pack_records(const Space& space, const T* from, T* to, u32 n, Bytes out, Bytes start) {
        for (; n != 0; --n, ++from, ++to) {
            out = pack_fields<FORM>(space, *from, *to, out, start);
        }
        return out;
    }
    template <Form FORM, class K, class V>
    OFF_NOINLINE static Bytes pack(const Space& space, const Map<K, V>& from, Map<K, V>& to, Bytes out, Bytes start) {
        constexpr MapForm FORM_OF = MAP_FORM<K, V>;
        const u32 n = from.size;
        if (n == 0) {
            store(&to, u64{0});
            return out;
        }
        const Bytes data = space.data(from);
        const u32 before = from.roomy() ? u32{Space::room_of(data).capacity} : n;
        const MapParts<K, V> parts(data, before, from.roomy());
        const bool roomy = FORM == Form::growing && from.roomy() && before != n && u64{n} * (sizeof(K) + sizeof(V)) >= 64;
        const u32 capacity = roomy ? std::max(std::min(before, n + n / 2), n + n / 8) : n;
        if (roomy) {
            new (out) Room{capacity, 0};
            out += sizeof(Room);
        }
        to.at = static_cast<u32>(out - start) | roomy;
        const MapParts<K, V> target(out, capacity, roomy);
        Bytes end = put(out, reinterpret_cast<const std::byte*>(parts.keys), u64{n} * sizeof(K));
        std::memset(end, 0, static_cast<std::size_t>(reinterpret_cast<Bytes>(target.values) - end));
        if (target.places != nullptr) {
            for (u32 i = 0; i != n; ++i) {
                target.places[i] = i;
            }
        }
        end = out + FORM_OF.bytes(capacity, roomy);
        if (parts.places == nullptr) {
            const Bytes last = put(reinterpret_cast<Bytes>(target.values), reinterpret_cast<const std::byte*>(parts.values),
                                   u64{n} * sizeof(V));
            std::memset(last, 0, static_cast<std::size_t>(end - last));
        } else {
            store(reinterpret_cast<Bytes>(target.values) + round_up(u64{n} * sizeof(V)) - 8, u64{0});
            for (u32 i = 0; i != n; ++i) {
                std::memcpy(static_cast<void*>(target.values + i), parts.values + parts.places[i], sizeof(V));
            }
            const Bytes last = reinterpret_cast<Bytes>(target.values) + round_up(u64{n} * sizeof(V));
            std::memset(last, 0, static_cast<std::size_t>(end - last));
        }
        if constexpr (Type<K>::holds) {
            for (u32 i = 0; i != n; ++i) {
                end = pack<FORM>(space, parts.keys[i], target.keys[i], end, start);
            }
        }
        if constexpr (Type<V>::holds) {
            for (u32 i = 0; i != n; ++i) {
                end = pack_fields<FORM>(space, parts.value(i), target.values[i], end, start);
            }
        }
        return end;
    }
    // The whole message at `out`, which has room for size_bytes() and SLACK, in the growing form for half as much again.
    template <Form FORM, class Root>
    static u32 pack_message(const Space& space, Bytes out) {
        std::memcpy(out + sizeof(Header), space.mBase + sizeof(Header), space.mRootEnd - sizeof(Header));
        const Root& root = *reinterpret_cast<const Root*>(space.mBase + sizeof(Header));
        const Bytes end =
            pack_fields<FORM>(space, root, *reinterpret_cast<Root*>(out + sizeof(Header)), out + space.mRootEnd, out);
        const u32 used = static_cast<u32>(end - out);
        store(out, Header{MARK, used, FINGERPRINT<Root>, 0, {}});
        return used;
    }

    // ------------------------------------------------ check

    // Is it what pack() writes? Every block has to lie exactly where pack() would put it, so none overlap, none are left out,
    // and nothing behind this has to look at a place again. Null if not.
    struct Check {
        const std::byte* start;
        const std::byte* end;
    };
    OFF_INLINE static bool zeros_behind(const std::byte* block, u64 bytes) {
        const u64 all = round_up(bytes);
        return all == bytes || load<u64>(block + all - 8) >> (64 - 8 * (all - bytes)) == 0;
    }
    template <class T>
    OFF_INLINE static const std::byte* check_field(const Check& c, const T& field, const std::byte* next) {
        if constexpr (!Type<T>::checks) {
            return next;
        } else if constexpr (Type<T>::kind == Kind::boolean) {
            return load<std::uint8_t>(&field) <= 1 ? next : nullptr;
        } else if constexpr (Type<T>::kind == Kind::array) {
            for (const auto& x : field) {
                next = check_field(c, x, next);
                if (next == nullptr) {
                    return nullptr;
                }
            }
            return next;
        } else if constexpr (Type<T>::kind == Kind::record) {
            const bool fine = Fields<T>::each(field, [&](const auto& x) OFF_LAMBDA {
                next = check_field(c, x, next);
                return next != nullptr;
            });
            return fine ? next : nullptr;
        } else {
            return check(c, field, next);
        }
    }
    OFF_INLINE static const std::byte* check(const Check& c, const Text& t, const std::byte* next) {
        const u32 at = t.at;
        const u32 n = t.size;
        if (at == static_cast<u32>(next - c.start)) {
            const u64 bytes = round_up(n);
            return n > IN_PLACE && bytes <= static_cast<u64>(c.end - next) && zeros_behind(next, n) ? next + bytes : nullptr;
        }
        const u64 word = load<u64>(&t);
        const u32 length = (at & 0xff) >> 2;
        // Empty, or in the handle: 1 to 7 characters, and zeros behind them.
        return word == 0 || ((at & 3) == 2 && length - 1 < IN_PLACE && (word >> 8 * length) >> 8 == 0) ? next : nullptr;
    }
    template <class T>
    OFF_INLINE static const std::byte* check(const Check& c, const List<T>& list, const std::byte* next) {
        const u32 n = list.size;
        if (list.at == 0) {
            return n == 0 ? next : nullptr;
        }
        const u64 bytes = u64{n} * sizeof(T);
        if (list.at != static_cast<u32>(next - c.start) || n == 0 || bytes > static_cast<u64>(c.end - next) ||
            !zeros_behind(next, bytes)) {
            return nullptr;
        }
        const T* const data = reinterpret_cast<const T*>(next);
        next += round_up(bytes);
        if constexpr (Type<T>::checks) {
            return check_all(c, data, n, next);
        }
        return next;
    }
    template <class T>
    OFF_NOINLINE static const std::byte* check_all(const Check& c, const T* x, u32 n, const std::byte* next) {
        for (; n != 0 && next != nullptr; --n, ++x) {
            next = check_field(c, *x, next);
        }
        return next;
    }
    template <class K, class V>
    OFF_NOINLINE static const std::byte* check(const Check& c, const Map<K, V>& map, const std::byte* next) {
        constexpr MapForm FORM = MAP_FORM<K, V>;
        const u32 n = map.size;
        if (map.at == 0) {
            return n == 0 ? next : nullptr;
        }
        if (map.at != static_cast<u32>(next - c.start) || n == 0 || FORM.bytes(n, false) > static_cast<u64>(c.end - next) ||
            !zeros_behind(next, u64{n} * sizeof(K)) || !zeros_behind(next + FORM.values(n, false), u64{n} * sizeof(V))) {
            return nullptr;
        }
        const K* const keys = reinterpret_cast<const K*>(next);
        const V* const values = reinterpret_cast<const V*>(next + FORM.values(n, false));
        next += FORM.bytes(n, false);
        if constexpr (std::is_same_v<K, Text>) {
            next = check_all(c, keys, n, next);
            if (next == nullptr) {
                return nullptr;
            }
            const auto text = [&](const Text& t) -> std::string_view {
                return t.in_place() ? std::string_view(reinterpret_cast<const char*>(&t) + 1, (t.at & 0xff) >> 2)
                                    : std::string_view(reinterpret_cast<const char*>(c.start + t.at), t.size);
            };
            for (u32 i = 1; i != n; ++i) {
                if (text(keys[i - 1]) >= text(keys[i])) {
                    return nullptr;
                }
            }
        } else {
            bool ascending = true;
            for (u32 i = 1; i < n; ++i) {
                ascending &= keys[i - 1] < keys[i];
            }
            if (!ascending) {
                return nullptr;
            }
        }
        if constexpr (Type<V>::checks) {
            return check_all(c, values, n, next);
        }
        return next;
    }
    template <class Root>
    static bool check_message(const std::byte* message, std::size_t bytes) {
        const Header h = load<Header>(message);
        const std::size_t root = sizeof(Header) + sizeof(Root);
        if (h.dead != 0 || (h.extra[0] | h.extra[1] | h.extra[2]) != 0 || !zeros_behind(message + sizeof(Header), sizeof(Root))) {
            return false;
        }
        const Check c{message, message + bytes};
        return check_field(c, *reinterpret_cast<const Root*>(message + sizeof(Header)), message + round_up(root)) == c.end;
    }

    // ------------------------------------------------ give, note, copy

    template <class T>
    OFF_INLINE static void give(Space& space, T& record) {
        containers(record, [&](auto& h) OFF_LAMBDA { give_one(space, h); });
    }
    OFF_INLINE static void give_one(Space& space, Text& t) {
        if (t.in_block()) {
            space.give_block(t, 1);
        }
    }
    template <class T>
    OFF_INLINE static void give_one(Space& space, List<T>& list) {
        if (list.in_block()) {
            if constexpr (Type<T>::holds) {
                give_all(space, reinterpret_cast<T*>(space.data(list)), list.size);
            }
            space.give_block(list, sizeof(T));
        }
    }
    template <class T>
    OFF_NOINLINE static void give_all(Space& space, T* x, u32 n) {
        for (; n != 0; --n, ++x) {
            give(space, *x);
        }
    }
    template <class K, class V>
    OFF_NOINLINE static void give_one(Space& space, Map<K, V>& map) {
        if (map.in_block()) {
            space[map].clear();
            if (map.in_block()) {
                MapBlocks::give(space, map, MAP_FORM<K, V>);
            }
        }
    }

    // For OFF_DEBUG: tells the space of all blocks of a message that came as a whole.
    template <class T>
    static void note(Space& space, const T& record) {
        containers(record, [&](const auto& h) { note_one(space, h); });
    }
    static void note_block(Space& space, const Handle& h) {
        space.mLedger.note(h.block() - (h.roomy() ? static_cast<u32>(sizeof(Room)) : 0));
    }
    static void note_one(Space& space, const Text& t) {
        if (t.in_block()) {
            note_block(space, t);
        }
    }
    template <class T>
    static void note_one(Space& space, const List<T>& list) {
        if (list.in_block()) {
            note_block(space, list);
            for (const T& x : std::as_const(space)[list]) {
                note(space, x);
            }
        }
    }
    template <class K, class V>
    static void note_one(Space& space, const Map<K, V>& map) {
        if (map.in_block()) {
            note_block(space, map);
            const auto all = std::as_const(space)[map];
            for (u32 i = 0; i != all.size(); ++i) {
                note(space, std::as_const(all.parts().keys[i]));
                note(space, std::as_const(all.parts().value(i)));
            }
        }
    }

    // Everything that is not a container is copied as bytes.
    template <class T>
    static void copy(Space& space, T& to, const Space& source, const T& from) {
        if constexpr (!Type<T>::holds) {
            to = from;
        } else if constexpr (Type<T>::kind == Kind::array) {
            for (std::size_t i = 0; i != from.size(); ++i) {
                copy(space, to[i], source, from[i]);
            }
        } else if constexpr (Type<T>::kind == Kind::record) {
            Fields<T>::both(from, to, [&](const auto& a, auto& b) { copy(space, b, source, a); });
        } else {
            copy_one(space, to, source, from);
        }
    }
    static void copy_one(Space& space, Text& to, const Space& source, const Text& from) { space.set_text(to, source[from]); }
    template <class T>
    static void copy_one(Space& space, List<T>& to, const Space& source, const List<T>& from) {
        if (&to == &from) {
            return;
        }
        const std::span<const T> all = source[from];
        const ListOf<T> target = space[to];
        if constexpr (!Type<T>::holds) {
            target.assign(all);
        } else {
            target.clear();
            target.reserve(all.size());
            for (const T& x : all) {
                copy(space, target.emplace_back(), source, x);
            }
        }
    }
    template <class K, class V>
    static void copy_one(Space& space, Map<K, V>& to, const Space& source, const Map<K, V>& from) {
        if (&to == &from) {
            return;
        }
        const MapOf<K, V> target = space[to];
        target.clear();
        target.reserve(from.size);
        for (auto [key, value] : source[from]) {
            copy(space, target[key], source, value);
        }
    }
};

template <class T>
OFF_INLINE void give_content(Space& space, T& record) {
    Walk::give(space, record);
}
template <class T>
void Space::copy(T& to, const Space& source, const T& from) {
    Walk::copy(*this, to, source, from);
}

}  // namespace off
