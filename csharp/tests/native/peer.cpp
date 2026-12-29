// The C++ side of the C# tests: XBuffer<Kitchen> behind a small C interface (../Differential.cs), and an XShared<Kitchen> that C#
// changes too (../Shared.cs). change() makes one change with the C++ containers; Ops.cs makes the same one through the C# views,
// with the same numbers.
#include "../messages.hpp"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/share.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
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
    explicit Peer(std::uint32_t limit) : buffer(limit) {}
    XBuffer<Kitchen> buffer;
    std::string packed;

    xbuffer::XDeltaSender<Kitchen> sender;
    std::string frame;
    XBuffer<Kitchen> follower;                 // of the buffer in C#
    xbuffer::XDeltaReceiver<Kitchen> receiver;
};

namespace {

// Every value that has a name, in order: Ops.Digest in C# computes the same.
struct Digest {
    std::uint64_t hash = 0xcbf2'9ce4'8422'2325;

    void byte(std::uint8_t value) { hash = (hash ^ value) * 0x100'0000'01b3; }
    void number(std::uint64_t value) {
        for (int i = 0; i != 8; ++i) {
            byte(static_cast<std::uint8_t>(value >> (8 * i)));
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
            number(value.size());
            for (const char c : value.view()) {
                byte(static_cast<std::uint8_t>(c));
            }
        } else if constexpr (kind == Kind::optional) {
            number(value.has_value());
            if (value) {
                add(*value);
            }
        } else if constexpr (kind == Kind::map) {
            number(value.size());
            for (const auto& [key, content] : value) {
                add(key);
                add(content);
            }
        } else if constexpr (kind == Kind::vector || kind == Kind::array) {
            if constexpr (kind == Kind::vector) {
                number(value.size());
            }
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
void set_item(Item& item, int v) {
    item = Item{};
    item.id = static_cast<std::uint32_t>(v);
    item.locked = v % 2 != 0;
    item.star = static_cast<std::byte>(v % 200);
    item.rolls = {v, v + 1, -v};
    item.path[1] = pos_of(v);
    item.table[1][2] = static_cast<std::int16_t>(v);
    if (v % 3 == 0) {
        item.price = v;
    }
    if (v % 4 == 0) {
        item.last = mode_of(v);
    }
    item.mark.is = static_cast<std::uint8_t>(v % 99);
    item.seen[1] = v % 5 == 0;
    item.code[4] = static_cast<char>('a' + v % 26);
}
void fill(Hero& hero, int v, std::string_view text) {
    hero.id = static_cast<std::uint32_t>(v);
    hero.alive = v % 2 != 0;
    hero.power = v * 0.25;
    hero.marks[static_cast<std::size_t>(v & 3)] = static_cast<std::uint16_t>(v);
    hero.name = text;
    set_item(hero.bag.emplace_back(), v);
}

struct Place {
    int i;
    template <class List>
    std::uint32_t in(const List& list) const {   // of an element
        return static_cast<std::uint32_t>(i) % static_cast<std::uint32_t>(list.size());
    }
    template <class List>
    auto to(List& list) const {     // where a new one goes
        return list.begin() + static_cast<std::uint32_t>(i) % static_cast<std::uint32_t>(list.size() + 1);
    }
    template <class List>
    void erase(List& list) const {
        if (!list.empty()) {
            list.erase(list.begin() + in(list));
        }
    }
};

// `i` and `j` choose places, `v` is a value, `text` a text.
void change(Kitchen& k, int op, int i, int j, int v, std::string_view text) {
    const Place at{i};
    const auto id = static_cast<std::uint32_t>(j);
    const std::uint64_t wide = static_cast<std::uint64_t>(j) * 0x1555'5555'5555'5555;   // over the whole range, signs too
    switch (op) {
    case 0:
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
        break;
    case 1:
        k.flag = v % 2 != 0;
        k.letter = static_cast<char>('a' + v % 26);
        k.raw = static_cast<std::byte>(v);
        k.mode = mode_of(v);
        k.level = level_of(v);
        k.region = v % 2 != 0 ? Region::west : Region::east;
        k.old = v % 2 != 0 ? old_a : old_b;
        k.pos = pos_of(v);
        break;
    case 2: set_item(k.item, v); break;
    case 3: k.mark.is = static_cast<std::uint8_t>(v); break;
    case 4: k.title = text; break;
    case 5: k.tags[static_cast<std::size_t>(i % 2)] = text; break;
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
    case 8: k.maybe_name.emplace() = text; break;
    case 9: k.maybe_name.reset(); break;
    case 10: fill(k.maybe_hero.emplace(), v, text); break;
    case 11: k.maybe_hero.reset(); break;
    case 12: fill(k.pair[static_cast<std::size_t>(i % 2)], v, text); break;
    case 13: fill(k.hero, v, text); break;
    case 14: k.scores.push_back(v); break;
    case 15: k.scores.insert(at.to(k.scores), v); break;
    case 16: at.erase(k.scores); break;
    case 17: {
        std::vector<std::int32_t> values(static_cast<std::size_t>(j) * 8);
        for (std::size_t n = 0; n != values.size(); ++n) {
            values[n] = v + static_cast<int>(n);
        }
        i % 2 != 0 ? k.scores.assign(values) : k.scores.append(values);
        break;
    }
    case 18:
        if (!k.scores.empty()) {
            k.scores[at.in(k.scores)] = v;
        }
        break;
    case 19: k.scores.reserve(k.scores.size() + id); break;
    case 20: k.doubles.push_back(v * 0.75); break;
    case 21: k.letters.push_back(static_cast<char>('a' + v % 26)); break;
    case 22: k.bits.push_back(v % 2 != 0); break;
    case 23: k.modes.push_back(mode_of(v)); break;
    case 24: set_item(k.items.emplace_back(), v); break;
    case 25: {
        Item item;
        set_item(item, v);
        k.items.insert(at.to(k.items), item);
        break;
    }
    case 26: at.erase(k.items); break;
    case 27:
        if (!k.items.empty()) {
            set_item(k.items[at.in(k.items)], v);
        }
        break;
    case 28: k.items.resize(id); break;
    case 29:
        if (XOptional<std::int32_t>& maybe = k.maybes.emplace_back(); v % 2 != 0) {
            maybe = v;
        }
        break;
    case 30: k.triples.push_back({v, j, -v}); break;
    case 31: at.erase(k.maybes); break;
    case 32: k.lines.emplace_back() = text; break;
    case 33: k.lines.resize(id); break;
    case 34: *k.lines.emplace(at.to(k.lines)) = text; break;
    case 35: at.erase(k.lines); break;
    case 36:
        if (!k.lines.empty()) {
            k.lines[at.in(k.lines)] = text;
        }
        break;
    case 37: k.grid.emplace_back(); break;
    case 38:
    case 39:
        if (!k.grid.empty()) {
            k.grid[at.in(k.grid)].push_back(v);
        }
        break;
    case 40: at.erase(k.grid); break;
    case 41:
    case 42: fill(k.heroes.emplace_back(), v, text); break;
    case 43: fill(*k.heroes.emplace(at.to(k.heroes)), v, text); break;
    case 44: at.erase(k.heroes); break;
    case 45: erase_if(k.heroes, [&](const Hero& hero) { return hero.id % 8 == static_cast<std::uint32_t>(v) % 8; }); break;
    case 46:
        if (!k.heroes.empty()) {
            k.heroes[at.in(k.heroes)].name = text;
        }
        break;
    case 47:
        if (!k.heroes.empty()) {
            set_item(k.heroes[at.in(k.heroes)].bag.emplace_back(), v);
        }
        break;
    case 48:
        if (!k.heroes.empty()) {
            Place{j}.erase(k.heroes[at.in(k.heroes)].bag);
        }
        break;
    case 49: erase_if(k.scores, [&](std::int32_t x) { return x % 4 == v % 4; }); break;
    case 50:
        if (!k.heroes.empty()) {
            k.hero = k.heroes[at.in(k.heroes)];
        }
        break;
    case 51: k.title.append(text); break;
    case 52: k.heroes.emplace_back() = k.hero; break;
    case 53: k.ledger[static_cast<std::int64_t>(wide)] = static_cast<std::uint16_t>(v); break;
    case 54: k.quests[id] = v; break;
    case 55: k.quests.erase(id); break;
    case 56:
        if (v % 4 != 0) {
            k.weights[static_cast<std::uint8_t>(j)] = v * 0.5;
        } else {
            k.weights.erase(static_cast<std::uint8_t>(j));
        }
        break;
    case 57:
        if (v % 4 != 0) {
            k.guids[wide] = v % 3 == 0;
        } else {
            k.guids.erase(wide);
        }
        break;
    case 58:
        if (v % 4 != 0) {
            set_item(k.by_level[level_of(j)], v);
        } else {
            k.by_level.erase(level_of(j));
        }
        break;
    case 59: fill(k.by_id[id], v, text); break;
    case 60: k.by_id.erase(id); break;
    case 61: k.groups[static_cast<std::int16_t>(j - 8)].push_back(v); break;
    case 62: k.groups.erase(static_cast<std::int16_t>(j - 8)); break;
    case 63: k.stats[text] = v; break;
    case 64: k.stats.erase(text); break;
    case 65:
        if (v % 3 != 0) {
            k.totals[text] = v;
        } else {
            k.totals.erase(text);
        }
        break;
    case 66: fill(k.by_name[text], v, text); break;
    case 67: k.by_name.erase(text); break;
    case 68: k.aliases[text] = text; break;
    case 69: k.aliases.erase(text); break;
    case 70:
        if (v % 4 != 0) {
            k.small[static_cast<std::int8_t>(wide >> 56)] = text;
        } else {
            k.small.erase(static_cast<std::int8_t>(wide >> 56));
        }
        break;
    case 71:
        k.by_id.reserve(k.by_id.size() + id);
        k.lines.reserve(k.lines.size() + id);
        break;
    default:
        switch (v % 16) {
        case 0: k.scores.clear(); break;
        case 1: k.lines.clear(); break;
        case 2: k.heroes.clear(); break;
        case 3: k.by_name.clear(); break;
        case 4: k.small.clear(); break;
        case 5: k.by_id.clear(); break;
        case 6: k.stats.clear(); break;
        case 7: k.title.clear(); break;
        case 8: k.grid.clear(); break;
        default: k.items.clear(); break;
        }
        break;
    }
}

const char* make_changes(Kitchen& k, const std::int32_t* changes, std::int32_t count, const char* texts) {
    for (std::int32_t n = 0; n != count; ++n, changes += 5) {
        change(k, changes[0], changes[1], changes[2], changes[3], {texts, static_cast<std::size_t>(changes[4])});
        texts += changes[4];
    }
    return texts;
}
std::int32_t code(xbuffer::XStatus status) { return static_cast<std::int32_t>(status.code()); }

}  // namespace

PEER_API Peer* PEER_CALL peer_new(std::uint32_t limit) { return new Peer(limit); }
PEER_API void PEER_CALL peer_free(Peer* p) { delete p; }

// One edit of `count` changes: five numbers for each, op, i, j, v and the length of its text. The texts follow each other.
PEER_API std::int32_t PEER_CALL peer_edit(Peer* p, const std::int32_t* changes, std::int32_t count, const char* texts) {
    return code(p->buffer.edit([&](Kitchen& k) { make_changes(k, changes, count, texts); }));
}

PEER_API const void* PEER_CALL peer_borrow(Peer* p, std::int32_t* bytes) {
    const xbuffer::XWire wire = p->buffer.borrow();
    *bytes = static_cast<std::int32_t>(wire.size());
    return wire.data();
}
PEER_API const void* PEER_CALL peer_pack(Peer* p, std::int32_t* bytes) {
    const bool packed = static_cast<bool>(p->buffer.pack(p->packed));
    *bytes = packed ? static_cast<std::int32_t>(p->packed.size()) : 0;
    return p->packed.data();
}
PEER_API std::uint64_t PEER_CALL peer_digest(Peer* p, std::int32_t follower) {
    Digest digest;
    (follower != 0 ? p->follower : p->buffer).read([&](const Kitchen& k) { digest.add(k); });
    return digest.hash;
}
PEER_API std::int32_t PEER_CALL peer_load(Peer* p, std::int32_t trusted, std::int32_t in_place, const void* message,
                                          std::int32_t bytes) {
    const XBytes from(static_cast<const std::byte*>(message), static_cast<std::size_t>(bytes));
    constexpr std::uint32_t LIMIT = 1 << 26;
    const auto load = [&](const auto& receiver) {
        if (in_place == 0) {
            return receiver.load(p->buffer, from);
        }
        XBuffer<Kitchen> memory;
        auto incoming = receiver.prepare(memory, from.size());
        if (incoming.status()) {
            std::memcpy(incoming.data(), from.data(), from.size());
        }
        return incoming.commit(p->buffer);
    };
    return code(trusted != 0 ? load(xbuffer::XReceiver<xbuffer::XLink::trusted>(LIMIT))
                             : load(xbuffer::XReceiver<xbuffer::XLink::untrusted>(LIMIT)));
}

// The next delta of the buffer; and one of C# for the follower.
PEER_API const void* PEER_CALL peer_next(Peer* p, std::int32_t* bytes) {
    *bytes = p->sender.next(p->buffer, p->frame) ? static_cast<std::int32_t>(p->frame.size()) : 0;
    return p->frame.data();
}
PEER_API std::int32_t PEER_CALL peer_apply(Peer* p, const void* frame, std::int32_t bytes) {
    return code(p->receiver.apply(p->follower, XBytes(static_cast<const std::byte*>(frame), static_cast<std::size_t>(bytes)), 1 << 26));
}

// ---- a buffer that C# reaches with XBuffer<Kitchen>.Attach(shared_handle(p))

struct SharedPeer {
    xbuffer::XShared<Kitchen> buffer;
    std::string packed;
    xbuffer::XDeltaSender<Kitchen> sender;
    std::string frame;
};
using Callback = void(PEER_CALL*)();

PEER_API SharedPeer* PEER_CALL shared_new(void) { return new SharedPeer; }
PEER_API void PEER_CALL shared_free(SharedPeer* p) { delete p; }
PEER_API void* PEER_CALL shared_handle(SharedPeer* p) { return p->buffer.handle(); }
// As peer_edit; `between` runs after half of the changes and can do anything that C# does.
PEER_API std::int32_t PEER_CALL shared_edit(SharedPeer* p, const std::int32_t* changes, std::int32_t count, const char* texts,
                                            Callback between) {
    return code(p->buffer.edit([&](Kitchen& k) {
        const std::int32_t half = between != nullptr ? count / 2 : count;
        texts = make_changes(k, changes, half, texts);
        if (between != nullptr) {
            between();
            make_changes(k, changes + 5 * half, count - half, texts);
        }
    }));
}
// The smallest change that there is, for the bench.
PEER_API void PEER_CALL shared_add(SharedPeer* p, std::int32_t by) {
    static_cast<void>(p->buffer.edit([&](Kitchen& k) { k.i32 += by; }));
}
PEER_API std::uint64_t PEER_CALL shared_digest(SharedPeer* p) {
    Digest digest;
    p->buffer.read([&](const Kitchen& k) { digest.add(k); });
    return digest.hash;
}
PEER_API const void* PEER_CALL shared_pack(SharedPeer* p, std::int32_t* bytes) {
    const bool packed = p->buffer.use([&](XBuffer<Kitchen>& buffer) { return static_cast<bool>(buffer.pack(p->packed)); });
    *bytes = packed ? static_cast<std::int32_t>(p->packed.size()) : 0;
    return p->packed.data();
}
PEER_API const void* PEER_CALL shared_next(SharedPeer* p, std::int32_t* bytes) {
    const bool written = p->buffer.use([&](XBuffer<Kitchen>& buffer) { return static_cast<bool>(p->sender.next(buffer, p->frame)); });
    *bytes = written ? static_cast<std::int32_t>(p->frame.size()) : 0;
    return p->frame.data();
}
PEER_API std::int32_t PEER_CALL shared_load(SharedPeer* p, const void* message, std::int32_t bytes) {
    const XBytes from(static_cast<const std::byte*>(message), static_cast<std::size_t>(bytes));
    return code(p->buffer.use(
        [&](XBuffer<Kitchen>& buffer) { return xbuffer::XReceiver<xbuffer::XLink::untrusted>(1 << 26).load(buffer, from); }));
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
