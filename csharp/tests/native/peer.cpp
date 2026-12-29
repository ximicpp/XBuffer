// The C++ side of the C# tests (../Differential.cs): XBuffer<Kitchen> behind a small C interface. peer_change makes changes with
// the C++ containers; Ops.cs makes the same ones through the C# views, with the same numbers. The message is one of its own, or
// that of a buffer in C#.
#include "../messages.hpp"

#include <xbuffer/debug.hpp>
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/share.hpp>
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#  define PEER_API extern "C" __declspec(dllexport)
#  define PEER_CALL __stdcall   // as XC_CALL
#else
#  define PEER_API extern "C" __attribute__((visibility("default")))
#  define PEER_CALL
#endif

using namespace kitchen;
using xbuffer::XBuffer;
using xbuffer::XBytes;

struct Peer {
    explicit Peer(std::uint32_t limit) : own(limit), buffer(&*own) {}
    explicit Peer(void* address) : buffer(XBuffer<Kitchen>::from(address)) {}
    xbuffer::XShared<Kitchen> own;
    XBuffer<Kitchen>* buffer;
    std::string packed;
    std::optional<xbuffer::image::Transaction> transaction;
    xbuffer::XDeltaSender<Kitchen> sender;
    std::string frame;
    XBuffer<Kitchen> follower;   // of the buffer in C#
    xbuffer::XDeltaReceiver<Kitchen> receiver;
};

namespace {

// Every value that has a name, in order: Ops.Digest in C# computes the same.
struct Digest {
    const XBuffer<Kitchen>& m;
    std::uint64_t hash = 0xcbf2'9ce4'8422'2325;

    void byte(std::uint8_t value) { hash = (hash ^ value) * 0x100'0000'01b3; }
    void number(std::uint64_t value) {
        for (int i = 0; i != 8; ++i) {
            byte(static_cast<std::uint8_t>(value >> (8 * i)));
        }
    }
    void add(std::string_view text) {
        number(text.size());
        for (const char c : text) {
            byte(static_cast<std::uint8_t>(c));
        }
    }
    template <class T>
    void add(const T& value) {
        using xbuffer::image::Kind;
        constexpr Kind kind = xbuffer::image::kind_of<T>();
        if constexpr (std::is_same_v<T, float>) {
            number(std::bit_cast<std::uint32_t>(value));
        } else if constexpr (std::is_same_v<T, double>) {
            number(std::bit_cast<std::uint64_t>(value));
        } else if constexpr (std::is_enum_v<T>) {
            add(static_cast<std::underlying_type_t<T>>(value));
        } else if constexpr (std::is_same_v<T, char>) {
            number(static_cast<std::uint8_t>(value));
        } else if constexpr (std::is_integral_v<T>) {
            number(static_cast<std::uint64_t>(static_cast<std::int64_t>(value)));
        } else if constexpr (kind == Kind::string) {
            add(m[value]);
        } else if constexpr (kind == Kind::optional) {
            number(value.has_value());
            if (value) {
                add(*value);
            }
        } else if constexpr (kind == Kind::map) {
            number(m[value].size());
            for (const auto& [key, content] : m[value]) {
                add(key);
                add(content);
            }
        } else if constexpr (kind == Kind::vector) {
            number(m[value].size());
            for (const auto& element : m[value]) {
                add(element);
            }
        } else if constexpr (kind == Kind::array) {
            for (const auto& element : value) {
                add(element);
            }
        } else if constexpr (kind == Kind::record) {
            xbuffer::image::Record<T>::each([&]<class V>(xbuffer::image::Member<V> member) {
                add(*xbuffer::image::object_at<V>(xbuffer::image::bytes_at(&value) + member.offset));
            });
        }
    }
};

Mode mode_of(int v) { return v % 3 == 0 ? Mode::run : v % 3 == 1 ? Mode::attack : Mode::dead; }
Level level_of(int v) { return v % 3 == 0 ? Level::low : v % 3 == 1 ? Level::zero : Level::high; }
Pos pos_of(int v) { return {static_cast<float>(v) * 0.5f, static_cast<float>(-v)}; }
Shot shot_of(int v) {
    Shot shot{};
    shot.id = static_cast<std::uint32_t>(v);
    shot.locked = v % 2 != 0;
    shot.star = static_cast<std::byte>(v % 200);
    shot.rolls = {v, v + 1, -v};
    shot.path[1] = pos_of(v);
    shot.table[1][2] = static_cast<std::int16_t>(v);
    shot.mark.is = static_cast<std::uint8_t>(v % 99);
    shot.seen[1] = v % 5 == 0;
    shot.code[4] = static_cast<char>('a' + v % 26);
    return shot;
}
Cell cell_of(int v) { return {static_cast<std::int16_t>(v % 5 - 2), static_cast<std::int16_t>(v % 7 - 3)}; }

// `i` and `j` choose places, `v` is a value, `text` a text.
struct Changes {
    XBuffer<Kitchen>& m;
    int i, j, v;
    std::string_view text;

    void fill(Item& item) const {
        item.id = static_cast<std::uint32_t>(v);
        item.locked = v % 2 != 0;
        item.star = static_cast<std::byte>(v % 200);
        item.price.reset();
        if (v % 3 == 0) {
            item.price = v;
        }
        item.last.reset();
        if (v % 4 == 0) {
            item.last = mode_of(v);
        }
        item.mark.is = static_cast<std::uint8_t>(v % 99);
    }
    void fill(Hero& hero) const {
        hero.id = static_cast<std::uint32_t>(v);
        hero.alive = v % 2 != 0;
        hero.power = v * 0.25;
        hero.marks[static_cast<std::size_t>(v & 3)] = static_cast<std::uint16_t>(v);
        m[hero.name] = text;
        fill(m[hero.bag].emplace_back());
    }

    // An element, and the place of a new one.
    template <class List>
    static std::uint32_t in(const List& list, int number) {
        return static_cast<std::uint32_t>(number) % list.size();
    }
    template <class List>
    auto to(const List& list) const {
        return list.begin() + static_cast<std::uint32_t>(i) % (list.size() + 1);
    }
    template <class List>
    static void erase(const List& list, int number) {
        if (!list.empty()) {
            list.erase(list.begin() + in(list, number));
        }
    }

    void values(Kitchen& k) const {
        k.i8 = static_cast<std::int8_t>(v);
        k.u8 = static_cast<std::uint8_t>(v);
        k.i16 = static_cast<std::int16_t>(v);
        k.u16 = static_cast<std::uint16_t>(v);
        k.i32 = v;
        k.u32 = static_cast<std::uint32_t>(v) * 3;
        k.i64 = std::int64_t{v} * -5;
        k.u64 = static_cast<std::uint64_t>(v) << 40;
        k.f32 = static_cast<float>(v) * 0.5f;
        k.f64 = v * 0.125;
    }
    void more_values(Kitchen& k) const {
        k.flag = v % 2 != 0;
        k.letter = static_cast<char>('a' + v % 26);
        k.raw = static_cast<std::byte>(v);
        k.mode = mode_of(v);
        k.level = level_of(v);
        k.region = v % 2 != 0 ? Region::west : Region::east;
        k.old = v % 2 != 0 ? old_a : old_b;
        k.pos = pos_of(v);
    }
    void clear(Kitchen& k) const {
        switch (v % 16) {
        case 0: m[k.scores].clear(); break;
        case 1: m[k.lines].clear(); break;
        case 2: m[k.heroes].clear(); break;
        case 3: m[k.by_name].clear(); break;
        case 4: m[k.small].clear(); break;
        case 5: m[k.by_id].clear(); break;
        case 6: m[k.stats].clear(); break;
        case 7: m[k.title].clear(); break;
        case 8: m[k.grid].clear(); break;
        case 9: m[k.areas].clear(); break;
        case 10: m[k.shots].clear(); break;
        default: m[k.items].clear(); break;
        }
    }

    void make(int op) const {
        Kitchen& k = *m;
        const auto id = static_cast<std::uint32_t>(j);
        const std::uint64_t wide = static_cast<std::uint64_t>(j) * 0x1555'5555'5555'5555;   // over the whole range, signs too
        switch (op) {
        case 0: values(k); break;
        case 1: more_values(k); break;
        case 2: fill(k.item); break;
        case 3:
            k.shot = shot_of(v);
            k.mark.is = static_cast<std::uint8_t>(v);
            break;
        case 4: m[k.title] = text; break;
        case 5: m[k.tags[static_cast<std::size_t>(i % 2)]] = text; break;
        case 6:
            k.quad[static_cast<std::size_t>(i % 4)] = v;
            k.path[static_cast<std::size_t>(j % 2)] = pos_of(v);
            k.switches[static_cast<std::size_t>(j % 3)] = v % 2 != 0;
            break;
        case 7:
            k.maybe.reset();
            k.maybe_pos.reset();
            if (v % 2 != 0) {
                k.maybe = v;
                k.maybe_pos = pos_of(v);
            }
            break;
        case 8: m[m[k.maybe_name].emplace()] = text; break;
        case 9: m[k.maybe_name].reset(); break;
        case 10: fill(m[k.maybe_hero].emplace()); break;
        case 11: m[k.maybe_hero].reset(); break;
        case 12: fill(k.pair[static_cast<std::size_t>(i % 2)]); break;
        case 13: fill(k.hero); break;
        case 14: m[k.scores].push_back(v); break;
        case 15: m[k.scores].insert(to(m[k.scores]), v); break;
        case 16: erase(m[k.scores], i); break;
        case 17: {
            std::vector<std::int32_t> numbers(static_cast<std::size_t>(j) * 8);
            for (std::size_t n = 0; n != numbers.size(); ++n) {
                numbers[n] = v + static_cast<int>(n);
            }
            i % 2 != 0 ? m[k.scores].assign(numbers) : m[k.scores].append(numbers);
            break;
        }
        case 18:
            if (const auto scores = m[k.scores]; !scores.empty()) {
                scores[in(scores, i)] = v;
            }
            break;
        case 19: m[k.scores].reserve(m[k.scores].size() + id); break;
        case 20: m[k.doubles].push_back(v * 0.75); break;
        case 21: m[k.letters].push_back(static_cast<char>('a' + v % 26)); break;
        case 22: m[k.bits].push_back(v % 2 != 0); break;
        case 23: m[k.modes].push_back(mode_of(v)); break;
        case 24: fill(m[k.items].emplace_back()); break;
        case 25: fill(*m[k.items].emplace(to(m[k.items]))); break;
        case 26: erase(m[k.items], i); break;
        case 27:
            if (const auto items = m[k.items]; !items.empty()) {
                fill(items[in(items, i)]);
            }
            break;
        case 28: m[k.items].resize(id); break;
        case 29:
            if (XOptional<std::int32_t>& maybe = m[k.maybes].emplace_back(); v % 2 != 0) {
                maybe = v;
            }
            break;
        case 30: m[k.triples].push_back({v, j, -v}); break;
        case 31: erase(m[k.maybes], i); break;
        case 32: m[k.lines].emplace_back(text); break;
        case 33: m[k.lines].resize(id); break;
        case 34: m[k.lines].insert(to(m[k.lines]), text); break;
        case 35: erase(m[k.lines], i); break;
        case 36:
            if (const auto lines = m[k.lines]; !lines.empty()) {
                m[lines[in(lines, i)]] = text;
            }
            break;
        case 37: m[k.grid].emplace_back(); break;
        case 38:
        case 39:
            if (const auto grid = m[k.grid]; !grid.empty()) {
                m[grid[in(grid, i)]].push_back(v);
            }
            break;
        case 40: erase(m[k.grid], i); break;
        case 41:
        case 42: fill(m[k.heroes].emplace_back()); break;
        case 43: fill(*m[k.heroes].emplace(to(m[k.heroes]))); break;
        case 44: erase(m[k.heroes], i); break;
        case 45: erase_if(m[k.heroes], [&](const Hero& hero) { return hero.id % 8 == static_cast<std::uint32_t>(v) % 8; }); break;
        case 46:
            if (const auto heroes = m[k.heroes]; !heroes.empty()) {
                m[heroes[in(heroes, i)].name] = text;
            }
            break;
        case 47:
            if (const auto heroes = m[k.heroes]; !heroes.empty()) {
                fill(m[heroes[in(heroes, i)].bag].emplace_back());
            }
            break;
        case 48:
            if (const auto heroes = m[k.heroes]; !heroes.empty()) {
                erase(m[heroes[in(heroes, i)].bag], j);
            }
            break;
        case 49: erase_if(m[k.scores], [&](std::int32_t x) { return x % 4 == v % 4; }); break;
        case 50:
            if (const auto heroes = m[k.heroes]; !heroes.empty()) {
                m.copy(k.hero, m, heroes[in(heroes, i)]);
            }
            break;
        case 51: m[k.title].append(text); break;
        case 52: {
            Hero& hero = m[k.heroes].emplace_back();
            m.copy(hero, m, k.hero);
            break;
        }
        case 53: m[k.ledger][static_cast<std::int64_t>(wide)] = static_cast<std::uint16_t>(v); break;
        case 54: m[k.quests][id] = v; break;
        case 55: m[k.quests].erase(id); break;
        case 56:
            if (v % 4 != 0) {
                m[k.weights][static_cast<std::uint8_t>(j)] = v * 0.5;
            } else {
                m[k.weights].erase(static_cast<std::uint8_t>(j));
            }
            break;
        case 57:
            if (v % 4 != 0) {
                m[k.guids][wide] = v % 3 == 0;
            } else {
                m[k.guids].erase(wide);
            }
            break;
        case 58:
            if (v % 4 != 0) {
                m[k.by_level][level_of(j)] = shot_of(v);
            } else {
                m[k.by_level].erase(level_of(j));
            }
            break;
        case 59: fill(m[k.by_id][id]); break;
        case 60: m[k.by_id].erase(id); break;
        case 61: m[m[k.groups][static_cast<std::int16_t>(j - 8)]].push_back(v); break;
        case 62: m[k.groups].erase(static_cast<std::int16_t>(j - 8)); break;
        case 63: m[k.stats][text] = v; break;
        case 64: m[k.stats].erase(text); break;
        case 65:
            if (v % 3 != 0) {
                m[k.totals][text] = v;
            } else {
                m[k.totals].erase(text);
            }
            break;
        case 66: fill(m[k.by_name][text]); break;
        case 67: m[k.by_name].erase(text); break;
        case 68: m[m[k.aliases][text]] = text; break;
        case 69: m[k.aliases].erase(text); break;
        case 70:
            if (v % 4 != 0) {
                m[m[k.small][static_cast<std::int8_t>(wide >> 56)]] = text;
            } else {
                m[k.small].erase(static_cast<std::int8_t>(wide >> 56));
            }
            break;
        case 71:
            m[k.by_id].reserve(m[k.by_id].size() + id);
            m[k.lines].reserve(m[k.lines].size() + id);
            break;
        case 72: m[k.shots].push_back(shot_of(v)); break;
        case 73: m[k.shots].insert(to(m[k.shots]), shot_of(v)); break;
        case 74: erase(m[k.shots], i); break;
        case 75:
            if (v % 4 != 0) {
                m[k.cells][cell_of(j)] += v;
            } else {
                m[k.cells].erase(cell_of(j));
            }
            break;
        case 76: fill(m[k.areas][cell_of(j)]); break;
        case 77: m[k.areas].erase(cell_of(j)); break;
        case 78: static_cast<void>(m.tidy()); break;
        default: clear(k); break;
        }
    }
};

std::int32_t code(xbuffer::XStatus status) { return static_cast<std::int32_t>(status.code()); }

}  // namespace

PEER_API Peer* PEER_CALL peer_new(std::uint32_t limit) { return new Peer(limit); }
PEER_API Peer* PEER_CALL peer_from(void* address) {   // null: no such message
    Peer* const peer = new Peer(address);
    return peer->buffer != nullptr ? peer : (delete peer, nullptr);
}
// Two buffers have the same blocks after the same changes if both have a ledger or none has. XChecks gives one to a buffer of C#,
// a debug build of this library to a buffer of C++. So all that are compared get one if one has it.
PEER_API void PEER_CALL peer_start_ledger(void* address, std::int32_t checked) {
    if (checked != 0 || XBUFFER_DEBUG != 0) {
        xbuffer::image::start_ledger(xbuffer::image::space_of(*XBuffer<Kitchen>::from(address)));
    }
}
PEER_API void PEER_CALL peer_free(Peer* p) { delete p; }
PEER_API void* PEER_CALL peer_address(const Peer* p) { return p->own.address(); }

// Five numbers for each change, op, i, j, v and the length of its text. The texts follow each other.
PEER_API void PEER_CALL peer_change(Peer* p, const std::int32_t* changes, std::int32_t count, const char* texts) {
    for (std::int32_t n = 0; n != count; ++n, changes += 5) {
        const std::string_view text{texts, static_cast<std::size_t>(changes[4])};
        Changes{*p->buffer, changes[1], changes[2], changes[3], text}.make(changes[0]);
        texts += changes[4];
    }
}

PEER_API const void* PEER_CALL peer_borrow(Peer* p, std::int32_t* bytes, std::int32_t* error) {
    const xbuffer::XWire wire = p->buffer->borrow();
    *error = code(wire.status());
    *bytes = static_cast<std::int32_t>(wire.size());
    return wire.data();
}
PEER_API const void* PEER_CALL peer_pack(Peer* p, std::int32_t* bytes, std::int32_t* error) {
    *error = code(p->buffer->pack(p->packed));
    *bytes = static_cast<std::int32_t>(p->packed.size());
    return p->packed.data();
}
PEER_API std::uint64_t PEER_CALL peer_digest(const Peer* p, std::int32_t follower) {
    const XBuffer<Kitchen>& buffer = follower != 0 ? p->follower : *p->buffer;
    Digest digest{buffer};
    digest.add(*buffer);
    return digest.hash;
}
// What xbuffer::transact() does, for changes that come in several calls. Without a transaction there is nothing to end.
PEER_API std::int32_t PEER_CALL peer_begin(Peer* p) {
    p->transaction.emplace(xbuffer::image::space_of(*p->buffer));
    if (p->transaction->root() != nullptr) {
        return 0;
    }
    const std::int32_t why = code(p->transaction->commit());
    p->transaction.reset();
    return why;
}
PEER_API std::int32_t PEER_CALL peer_end(Peer* p, std::int32_t keep) {
    const std::int32_t result = code(keep != 0 ? p->transaction->commit() : p->transaction->refuse());
    p->transaction.reset();
    return result;
}
// The next delta of the buffer; and one of C# for the follower.
PEER_API const void* PEER_CALL peer_next(Peer* p, std::int32_t* bytes, std::int32_t* error) {
    p->frame.clear();
    *error = code(p->sender.next(*p->buffer, p->frame).status());
    *bytes = static_cast<std::int32_t>(p->frame.size());
    return p->frame.data();
}
PEER_API std::int32_t PEER_CALL peer_apply(Peer* p, const void* frame, std::int32_t bytes) {
    return code(p->receiver.apply(p->follower, XBytes(static_cast<const std::byte*>(frame), static_cast<std::size_t>(bytes)), 1 << 26));
}
PEER_API std::int32_t PEER_CALL peer_load(Peer* p, std::int32_t trusted, std::int32_t in_place, const void* message,
                                          std::int32_t bytes) {
    const XBytes from(static_cast<const std::byte*>(message), static_cast<std::size_t>(bytes));
    constexpr std::uint32_t LIMIT = 1 << 26;
    const auto load = [&](const auto& receiver) {
        if (in_place == 0) {
            return receiver.load(*p->buffer, from);
        }
        XBuffer<Kitchen> memory;
        auto incoming = receiver.prepare(memory, from.size());
        if (incoming.status()) {
            std::memcpy(incoming.data(), from.data(), from.size());
        }
        return incoming.commit(*p->buffer);
    };
    return code(trusted != 0 ? load(xbuffer::XReceiver<xbuffer::XLink::trusted>(LIMIT))
                             : load(xbuffer::XReceiver<xbuffer::XLink::untrusted>(LIMIT)));
}

// The hello of a program that knows Kitchen, the first version of Profile and WorldView. The return value is its size.
PEER_API std::int32_t PEER_CALL peer_hello(char* to, std::int32_t room) {
    const std::string hello = xbuffer::handshake_hello<Kitchen, Profile1, WorldView>();
    std::memcpy(to, hello.data(), std::min(hello.size(), static_cast<std::size_t>(room)));
    return static_cast<std::int32_t>(hello.size());
}
PEER_API std::int32_t PEER_CALL peer_check_hello(const void* hello, std::int32_t bytes) {
    return code(xbuffer::handshake_check<Kitchen, Profile1, WorldView>(
        XBytes(static_cast<const std::byte*>(hello), static_cast<std::size_t>(bytes))));
}

// The name of an XErrc, or null.
PEER_API const char* PEER_CALL peer_error_name(std::int32_t number) {
    constexpr const char* NAMES[] = {"ok",       "over_limit", "no_memory",   "busy",    "refused",    "no_space",
                                     "wrong_type", "not_compact", "damaged", "misaligned", "need_whole"};
    static_assert(std::size(NAMES) == static_cast<std::size_t>(xbuffer::XErrc::need_whole) + 1);
    return static_cast<std::size_t>(number) < std::size(NAMES) ? NAMES[number] : nullptr;
}
