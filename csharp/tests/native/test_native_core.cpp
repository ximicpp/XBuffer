// The C interface of the native library as a program without .NET sees it: it makes the same random changes through
// xbuffer_core.h, along what the comments there say, and with XBuffer<T>, and both send the same bytes. Then the life of a
// buffer, one message with C++, what the checks find, transactions and deltas. This test runs on every platform that a package has
// a library for.
#include "describe.hpp"

#include <xbuffer/debug.hpp>
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/share.hpp>
#include <xbuffer/ext/transact.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iterator>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>

struct Cell {
    std::int16_t x;
    std::int16_t y;
};
struct Unit {
    std::uint32_t id;
    std::int32_t hp = 100;
    xbuffer::XString name;
    xbuffer::XOptional<std::int32_t> armor;
    xbuffer::XVector<std::int32_t> path;
    xbuffer::XMap<std::uint8_t, std::uint16_t> skills;
};
struct Tile {
    xbuffer::XString label;
    std::array<std::int64_t, 5> sums;
};
struct World {
    std::uint64_t tick;
    xbuffer::XVector<Unit> units;
    xbuffer::XVector<std::int32_t> scores;
    xbuffer::XVector<xbuffer::XString> lines;
    xbuffer::XMap<xbuffer::XString, Unit> named;
    xbuffer::XMap<std::uint32_t, Tile> tiles;
    xbuffer::XMap<Cell, std::int32_t> cells;
    xbuffer::XOptional<xbuffer::XString> title;
};
XBUFFER_RECORD(Cell, x, y)
XBUFFER_RECORD(Unit, id, hp, name, armor, path, skills)
XBUFFER_RECORD(Tile, label, sums)
XBUFFER_RECORD(World, tick, units, scores, lines, named, tiles, cells, title)
XBUFFER_MESSAGE(World, "test.World")

namespace {

using xbuffer::XBuffer;
using xbuffer::XErrc;

void check(bool ok, const char* what, int line) {
    if (!ok) {
        std::printf("test_native_core: FAILED in line %d: %s\n", line, what);
        std::exit(1);
    }
}
#define REQUIRE(...) check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

constexpr std::uint32_t OK = 0;
constexpr std::uint32_t code(XErrc error) { return static_cast<std::uint32_t>(error); }

const XMessage* world_message() {
    static const XMessage* const message = [] {
        std::uint64_t fingerprint = 0;
        const XMessage* const made = describe_message<World>(fingerprint);
        REQUIRE(fingerprint == xbuffer::fingerprint<World>());
        return made;
    }();
    return message;
}

// ---------------------------------------------------------------- what a program does by itself

struct Handle {
    std::uint32_t at, size;
};
Handle* handle_of(void* field) { return static_cast<Handle*>(field); }

std::uint8_t* unit_at(XCtl* c, std::uint32_t unit) {
    const std::uint32_t offset = unit * 8;
    if (offset < c->first_bytes) {
        return c->first + offset;
    }
    if (offset - c->last_from < c->last_bytes) {
        return c->last + (offset - c->last_from);
    }
    return static_cast<std::uint8_t*>(xc_at(c, offset));
}
// Before a place is given out while `stamp` is 0. The root tells which number is the newest.
void look(XCtl* c, const void* place, std::size_t bytes) {
    if (c->stamp != c->current) {
        std::uint32_t why = 0;
        const std::uint32_t now = xc_look(c, c->first + 32, 8, c->current, &why);
        REQUIRE(now != 0 && xc_look(c, place, static_cast<std::uint32_t>(bytes), now, &why) != 0);
    }
}
World& root_of(XCtl* c) {
    if (c->enter == XC_EMPTY) {
        REQUIRE(xc_take_memory(c) == OK);
    }
    if (c->enter == XC_UNTOUCHED) {
        c->enter = 0;
    }
    look(c, c->first + 32, sizeof(World));
    return *reinterpret_cast<World*>(c->first + 32);
}
template <class Field>
std::uint32_t size_of(Field& list) {
    return handle_of(&list)->size;
}
template <class T, class Field>
T* elements_of(XCtl* c, Field& list) {
    T* const elements = reinterpret_cast<T*>(unit_at(c, handle_of(&list)->at / 8));
    look(c, elements, size_of(list) * sizeof(T));
    return elements;
}
// A push that finds its room as C# does.
template <class T, class Field>
T* push(XCtl* c, Field& list, const T* value = nullptr) {
    Handle& handle = *handle_of(&list);
    const std::uint32_t there = handle.at - c->last_from;
    std::uint8_t* content = nullptr;
    if (std::rotr(handle.at, 3) < c->room_first) {
        content = c->first + handle.at;
    } else if (std::rotr(there, 3) < c->room_last) {
        content = c->last + there;
    }
    if (content == nullptr || handle.size >= reinterpret_cast<const std::uint32_t*>(content)[-2]) {
        return static_cast<T*>(xc_push(c, describe<Field>(), &list, value));
    }
    T* const place = reinterpret_cast<T*>(content) + handle.size++;
    if (value != nullptr) {
        std::memcpy(static_cast<void*>(place), value, sizeof(T));
    } else {
        ::new (static_cast<void*>(place)) T{};
    }
    return place;
}

// The value of this key, a new one if it is not there.
template <class V, class Field>
V* value_of(XCtl* c, Field& map, const void* key, std::uint32_t length) {
    std::uint32_t index = 0;
    void* value = xc_find(c, describe<Field>(), &map, key, length, &index);
    if (value == nullptr) {
        value = xc_insert_entry(c, describe<Field>(), &map, index, key, length);
        std::uint32_t again = 0;
        REQUIRE(xc_find(c, describe<Field>(), &map, key, length, &again) == value && again == index);
    }
    look(c, value, sizeof(V));
    REQUIRE(xc_value(c, describe<Field>(), &map, index) == value);
    return static_cast<V*>(value);
}
template <class Field>
void remove_key(XCtl* c, Field& map, const void* key, std::uint32_t length) {
    std::uint32_t index = 0;
    if (xc_find(c, describe<Field>(), &map, key, length, &index) != nullptr) {
        xc_erase_entry(c, describe<Field>(), &map, index);
    }
}

std::uint32_t length_of(std::string_view text) { return static_cast<std::uint32_t>(text.size()); }
void set_text(XCtl* c, xbuffer::XString& text, std::string_view value) { xc_set_text(c, &text, value.data(), length_of(value)); }

// ---------------------------------------------------------------- the same changes on both sides

// With a ledger a buffer keeps for a while what nobody uses any more. So that both have the same blocks, both have one: in debug
// builds, and while there are checks, which start one.
class Twins {
public:
    explicit Twins(bool watched) : mLedger(XBUFFER_DEBUG || watched), mOther(new_twin()) {
        if (mLedger) {
            xbuffer::image::start_ledger(xbuffer::image::space_of(mBuffer));
        }
    }
    ~Twins() {
        xc_free(mOther);
        xc_free(mIncoming);
        xc_free(mOld);
        xc_free(mFollower);
        REQUIRE(xc_free_sender(mSender) == OK);
    }

    void change() {
        World& a = *mBuffer;
        World& b = root_of(mOther);
        XCtl* const c = mOther;
        XBuffer<World>& m = mBuffer;
        const std::uint32_t kind = below(26);
        switch (kind) {
        case 0:
            a.tick = b.tick = mRandom();
            break;
        case 1:
        case 2:
        case 3: {
            Unit& ours = m[a.units].emplace_back();
            Unit& theirs = *push<Unit>(c, b.units);
            fill(ours, theirs);
            break;
        }
        case 4:
        case 5:
            if (const std::uint32_t size = m[a.units].size(); size != 0) {
                const std::uint32_t at = below(size);
                fill(m[a.units][at], elements_of<Unit>(c, b.units)[at]);
            }
            break;
        case 6:
            if (const std::uint32_t size = m[a.units].size(); size != 0) {
                const std::uint32_t at = below(size), count = 1 + below(std::min(3u, size - at));
                m[a.units].erase(m[a.units].begin() + at, m[a.units].begin() + at + count);
                xc_erase(c, describe<decltype(b.units)>(), &b.units, at, count);
            }
            break;
        case 7: {
            const std::uint32_t at = below(m[a.units].size() + 1);
            Unit& ours = *m[a.units].emplace(m[a.units].begin() + at);
            Unit& theirs = *static_cast<Unit*>(xc_insert(c, describe<decltype(b.units)>(), &b.units, at, 1, nullptr));
            REQUIRE(&theirs == elements_of<Unit>(c, b.units) + at);
            fill(ours, theirs);
            break;
        }
        case 8:
            if (below(8) == 0) {
                const std::uint32_t kept = below(m[a.units].size() + 4);
                m[a.units].resize(kept);
                xc_resize(c, describe<decltype(b.units)>(), &b.units, kept);
            }
            break;
        case 9:
        case 10:
        case 11: {
            const std::int32_t score = static_cast<std::int32_t>(mRandom());
            m[a.scores].push_back(score);
            push<std::int32_t>(c, b.scores, &score);
            break;
        }
        case 12: {   // a part of the list goes into the list
            const std::uint32_t size = m[a.scores].size(), at = below(size + 1), from = below(size + 1);
            const std::uint32_t count = below(std::min(6u, size - from + 1));
            const std::int32_t* const ours = m[a.scores].begin() + from;
            m[a.scores].insert(m[a.scores].begin() + at, ours, ours + count);
            xc_insert(c, describe<decltype(b.scores)>(), &b.scores, at, count, elements_of<std::int32_t>(c, b.scores) + from);
            break;
        }
        case 13: {
            std::vector<std::int32_t> scores(below(40));
            std::iota(scores.begin(), scores.end(), static_cast<std::int32_t>(below(1000)));
            m[a.scores].assign(scores);
            xc_assign(c, describe<decltype(b.scores)>(), &b.scores, scores.data(), static_cast<std::uint32_t>(scores.size()));
            break;
        }
        case 14: {
            const std::string text = a_text();
            const std::uint32_t at = below(m[a.lines].size() + 1);
            m[a.lines].insert(m[a.lines].begin() + at, text);
            xc_insert_text(c, &b.lines, at, text.data(), length_of(text));
            break;
        }
        case 15:
            if (const std::uint32_t size = m[a.lines].size(); size != 0) {   // one of the list's own texts, and a longer one
                const std::uint32_t from = below(size);
                m[a.lines].emplace_back(m[m[a.lines][from]]);
                const Handle text = *handle_of(elements_of<xbuffer::XString>(c, b.lines) + from);
                const bool in_place = (text.at & 2) != 0;
                xc_insert_text(c, &b.lines, size_of(b.lines),
                               in_place ? reinterpret_cast<const char*>(elements_of<xbuffer::XString>(c, b.lines) + from) + 1
                                        : reinterpret_cast<const char*>(unit_at(c, text.at / 8)),
                               in_place ? (text.at & 0xff) >> 2 : text.size);
                m[m[a.lines][size]].append(" and more");
                xc_append_text(c, elements_of<xbuffer::XString>(c, b.lines) + size, " and more", 9);
            }
            break;
        case 16:
            if (m[a.lines].size() > 20) {
                m[a.lines].clear();
                xc_clear_elements(c, describe<decltype(b.lines)>(), &b.lines);
            }
            break;
        case 17:
        case 18: {
            const std::string key = a_text();
            fill(m[a.named][key], *value_of<Unit>(c, b.named, key.data(), length_of(key)));
            break;
        }
        case 19: {
            const std::string key = a_text();
            m[a.named].erase(key);
            remove_key(c, b.named, key.data(), length_of(key));
            break;
        }
        case 20:
        case 21: {
            const std::uint32_t key = below(60);
            const std::string label = a_text();
            Tile& ours = m[a.tiles][key];
            Tile& theirs = *value_of<Tile>(c, b.tiles, &key, 4);
            ours.sums[key % 5] += key;
            theirs.sums[key % 5] += key;
            m[ours.label] = label;
            set_text(c, theirs.label, label);
            break;
        }
        case 22: {
            const std::uint32_t key = below(60);
            m[a.tiles].erase(key);
            remove_key(c, b.tiles, &key, 4);
            break;
        }
        case 23: {
            const Cell key{static_cast<std::int16_t>(below(9) - 4), static_cast<std::int16_t>(below(9) - 4)};
            if (below(3) != 0) {
                m[a.cells][key] += 5;
                *value_of<std::int32_t>(c, b.cells, &key, sizeof(key)) += 5;
            } else {
                m[a.cells].erase(key);
                remove_key(c, b.cells, &key, sizeof(key));
            }
            break;
        }
        case 24:
            if (below(3) == 0) {
                m[a.title].reset();
                xc_reset(c, describe<decltype(b.title)>(), &b.title);
            } else {
                const std::string title = a_text();
                m[m[a.title].emplace()] = title;
                set_text(c, *static_cast<xbuffer::XString*>(xc_emplace(c, describe<decltype(b.title)>(), &b.title)), title);
            }
            break;
        default:
            if (const std::uint32_t size = m[a.units].size(); size > 1) {
                if (below(2) == 0) {   // one unit gets the content of another
                    const std::uint32_t to = below(size), from = below(size);
                    m.copy(m[a.units][to], m, m[a.units][from]);
                    Unit* const units = elements_of<Unit>(c, b.units);
                    xc_copy_value(c, describe<Unit>(), units + to, c, units + from);
                } else {
                    std::vector<std::uint64_t> gone(size / 64 + 1);
                    for (std::uint32_t i = 0; i != size; ++i) {
                        gone[i / 64] |= std::uint64_t{m[a.units][i].id % 7 == 0} << i % 64;
                    }
                    erase_if(m[a.units], [](const Unit& unit) { return unit.id % 7 == 0; });
                    xc_erase_marked(c, describe<decltype(b.units)>(), &b.units, gone.data());
                }
            }
            break;
        }
        if (xc_size(c) != m.size_bytes()) {
            std::printf("test_native_core: FAILED: other blocks after a change of kind %u\n", kind);
            std::exit(1);
        }
    }

    void begin_transaction() {
        mOurTransaction.emplace(xbuffer::image::space_of(mBuffer));
        REQUIRE(mOurTransaction->root() != nullptr);
        REQUIRE(xc_begin_transaction(mOther, below(4) != 0 ? mSender : nullptr, mMemory, &mSaved) == OK);
        REQUIRE(mOther->enter == XC_HELD && mOther->stamp == 0 && mOther->room_first == 0);
        mBefore.assign(mOther->first, mOther->first + xc_size(mOther));
        // Nothing of rule 1 inside of it.
        std::uint32_t size = 0;
        const void* start = nullptr;
        alignas(8) char memory[XC_TRANSACTION];
        XFrame frame;
        XSaved saved;
        REQUIRE(xc_borrow(mOther, &start, &size) == code(XErrc::busy) && xc_clear(mOther) == code(XErrc::busy));
        REQUIRE(xc_begin_transaction(mOther, nullptr, memory, &saved) == code(XErrc::busy));
        REQUIRE(xc_next(mSender, mOther, &frame) == code(XErrc::busy) && xc_free(mOther) == code(XErrc::busy));
    }
    void end_transaction(bool keep) {
        const XErrc ours = (keep ? mOurTransaction->commit() : mOurTransaction->refuse()).code();
        mOurTransaction.reset();
        REQUIRE(xc_end_transaction(mMemory, keep) == code(ours) && ours == (keep ? XErrc::ok : XErrc::refused));
        REQUIRE(xc_size(mOther) == mBuffer.size_bytes());
        if (!keep) {
            REQUIRE(xc_size(mOther) == mBefore.size() && std::memcmp(mOther->first, mBefore.data(), mBefore.size()) == 0);
        }
    }
    // Each side sends what has changed, and the other one follows it.
    void send_changes() {
        XFrame theirs;
        REQUIRE(xc_next(mSender, mOther, &theirs) == OK);
        std::string ours;
        const xbuffer::XDeltaFrame frame = mOurSender.next(xbuffer::image::space_of(mBuffer), ours);
        REQUIRE(bool(frame.status()) && (theirs.whole != 0) == frame.whole());
        const std::span<const std::uint8_t> bytes(theirs.start, theirs.bytes);
        REQUIRE(bool(mOurReceiver.apply(xbuffer::image::space_of(mOurFollower), std::as_bytes(bytes), 1u << 20)));
        REQUIRE(xc_apply(mFollower, &mStream, ours.data(), length_of(ours), 1u << 20, 1) == OK);
        std::string content;
        REQUIRE(bool(mOurFollower.pack(content)) && content == pack());
        content.assign(xc_size(mFollower) + 32, '\0');
        std::uint32_t size = length_of(content);
        REQUIRE(xc_pack_into(mFollower, content.data(), &size) == OK && std::string_view(content).substr(0, size) == pack());
        if (below(30) == 0) {   // somebody joins
            REQUIRE(xc_whole(mSender, &theirs) == OK && theirs.whole != 0);
            XStream stream{};
            REQUIRE(xc_apply(mFollower, &stream, theirs.start, theirs.bytes, 1u << 20, 1) == OK);
            REQUIRE(xc_apply(mFollower, &mStream, ours.data(), length_of(ours), 1u << 20, 1) ==
                    code(frame.whole() ? XErrc::ok : XErrc::need_whole));
            mOurSender.restart();
            xc_restart(mSender);
        }
    }
    // A call of rule 1 on both sides, and a comparison of the bytes.
    void finish_round() {
        switch (below(8)) {
        case 0:
            REQUIRE(bool(mBuffer.tidy()) && xc_tidy(mOther) == OK);
            break;
        case 1:
            REQUIRE(xc_reserve(mOther, 4096) == code(mBuffer.reserve(4096).code()));
            break;
        case 2: {
            const std::string packed = pack();
            REQUIRE(bool(RECEIVER.load(mBuffer, packed)) && xc_load(mOther, packed.data(), length_of(packed), 1, 1u << 20) == OK);
            break;
        }
        case 3: {   // what has come is received without a copy
            const std::string packed = pack();
            const std::uint32_t bytes = length_of(packed);
            const bool damaged = below(2) == 0;
            void* memory = nullptr;
            REQUIRE(xc_prepare(mIncoming, damaged ? mOld : mOther, bytes, 1u << 20, &memory) == OK && memory == mIncoming->first);
            std::memcpy(memory, packed.data(), packed.size());
            XBuffer<World> old;
            xbuffer::XIncoming<World> ours = RECEIVER.prepare(damaged ? old : mBuffer, packed.size());
            REQUIRE(bool(ours) && ours.size() == packed.size());
            std::memcpy(ours.data(), packed.data(), packed.size());
            if (damaged) {
                static_cast<char*>(memory)[4] ^= 8;   // in `used`
                REQUIRE(xc_commit(mIncoming, mOther, bytes, 1, 1u << 20) == code(XErrc::damaged));
                REQUIRE(pack() == packed);
                static_cast<char*>(memory)[4] ^= 8;
            }
            REQUIRE(xc_commit(mIncoming, mOther, bytes, 1, 1u << 20) == OK && mIncoming->enter == XC_EMPTY);
            REQUIRE(bool(ours.commit(mBuffer)));
            break;
        }
        case 4: {
            XCtl* const copy = new_twin();
            REQUIRE(xc_copy(copy, mOther) == OK);
            std::swap(mOther, const_cast<XCtl*&>(copy));
            REQUIRE(xc_free(copy) == OK);
            XBuffer<World> ours;
            REQUIRE(bool(ours.copy_from(mBuffer)));
            mBuffer = std::move(ours);
            break;
        }
        default:
            break;
        }
        REQUIRE(xc_size(mOther) == mBuffer.size_bytes());
        static_cast<void>(pack());
        const xbuffer::XWire ours = mBuffer.borrow();
        const void* theirs = nullptr;
        std::uint32_t bytes = 0;
        REQUIRE(xc_borrow(mOther, &theirs, &bytes) == code(ours.status().code()));
        // The same blocks at the same places. What lies in the room of a block is left to chance.
        REQUIRE(bytes == ours.size() && std::memcmp(theirs, ours.data(), 32 + sizeof(World)) == 0);
        REQUIRE(theirs == mOther->first && mOther->last == nullptr && mOther->last_bytes == 0);
    }
    void clear() {
        REQUIRE(bool(mBuffer.clear()) && xc_clear(mOther) == OK);
        REQUIRE(root_of(mOther).tick == 0 && size_of(root_of(mOther).units) == 0);
    }
    std::uint32_t below(std::uint32_t end) { return static_cast<std::uint32_t>(mRandom() % end); }
    XCtl* other() { return mOther; }

private:
    static constexpr xbuffer::XReceiver<xbuffer::XLink::untrusted> RECEIVER{1u << 20};
    XCtl* new_twin() const {
        XCtl* const made = xc_new(world_message(), xbuffer::image::MAX_USED);
        REQUIRE(made != nullptr);
        if (mLedger) {
            xbuffer::image::start_ledger(*reinterpret_cast<xbuffer::image::Space*>(made));
        }
        return made;
    }
    std::string pack() {
        std::string ours;
        REQUIRE(bool(mBuffer.pack(ours)));
        std::string theirs(xc_size(mOther) + 32, '\0');
        std::uint32_t bytes = length_of(theirs);
        REQUIRE(xc_pack_into(mOther, theirs.data(), &bytes) == OK);
        theirs.resize(bytes);
        REQUIRE(ours == theirs);
        std::uint32_t few = 40;
        REQUIRE(xc_pack_into(mOther, theirs.data(), &few) == code(XErrc::no_space) && few == bytes);
        return ours;
    }
    std::string a_text() {
        static constexpr std::string_view TEXTS[]{"", "a", "Ada", "warrior", "Archer 1", "Archer 2", "a text that takes a block of its own"};
        std::string text(TEXTS[below(std::size(TEXTS))]);
        return below(2) != 0 ? text : text + std::to_string(below(30));
    }
    void fill(Unit& a, Unit& b) {
        XCtl* const c = mOther;
        XBuffer<World>& m = mBuffer;
        a.id = b.id = below(1000);
        const std::string name = a_text();
        m[a.name] = name;
        set_text(c, b.name, name);
        const std::int32_t step = static_cast<std::int32_t>(below(100));
        m[a.path].push_back(step);
        push<std::int32_t>(c, b.path, &step);
        const std::uint8_t skill = static_cast<std::uint8_t>(below(20));
        m[a.skills][skill] = *value_of<std::uint16_t>(c, b.skills, &skill, 1) = 7;
        if (below(2) == 0) {
            a.armor = step;
            *static_cast<std::int32_t*>(xc_emplace(c, describe<decltype(b.armor)>(), &b.armor)) = step;
        } else {
            a.armor.reset();
            xc_reset(c, describe<decltype(b.armor)>(), &b.armor);
        }
    }

    std::mt19937_64 mRandom{20261229};
    const bool mLedger;
    XBuffer<World> mBuffer;
    XCtl* mOther;
    XCtl* mIncoming = xc_new(world_message(), xbuffer::image::MAX_USED);
    XCtl* mOld = xc_new(world_message(), xbuffer::image::MAX_USED);

    std::optional<xbuffer::image::Transaction> mOurTransaction;
    alignas(8) char mMemory[XC_TRANSACTION];
    XSaved mSaved;
    std::vector<std::uint8_t> mBefore;

    xbuffer::image::DeltaSender mOurSender;
    XSender* mSender = xc_new_sender();
    XBuffer<World> mOurFollower;   // of mOther
    xbuffer::image::DeltaReceiver mOurReceiver;
    XCtl* mFollower = xc_new(world_message(), xbuffer::image::MAX_USED);   // of mBuffer
    XStream mStream{};
};

void test_same_changes(bool watched, int rounds) {
    Twins twins(watched);
    for (int round = 0; round != rounds; ++round) {
        XCtl* const c = twins.other();
        if (watched) {
            REQUIRE(xc_start_checks(c) == OK && c->stamp == 0 && c->room_first == 0 && c->room_last == 0);
        }
        const std::uint32_t kind = twins.below(4);
        if (kind == 0) {
            twins.begin_transaction();
        }
        for (std::uint32_t i = twins.below(60); i != 0; --i) {
            twins.change();
            if (kind == 1 && i % 8 == 0) {
                twins.begin_transaction();
                twins.change();
                twins.change();
                twins.end_transaction(twins.below(3) != 0);
            }
        }
        if (kind == 0) {
            twins.end_transaction(twins.below(3) != 0);
        }
        if (watched) {
            xc_stop_checks(c);
        }
        REQUIRE(c->stamp == c->current);
        if (kind == 0 || twins.below(4) == 0) {
            twins.send_changes();
        }
        twins.finish_round();
        if (twins.below(50) == 0) {
            twins.clear();
        }
    }
}

// ---------------------------------------------------------------- the life of a buffer

void test_life() {
    XCtl* const c = xc_new(world_message(), 200);
    REQUIRE(c->enter == XC_EMPTY && c->current != 0 && c->stamp == c->current && xc_memory(c) == 0);
    REQUIRE(reinterpret_cast<const World*>(c->first + 32)->tick == 0);   // T{} can be read
    root_of(c).tick = 5;
    const std::uint32_t before = c->current;
    const void* start = nullptr;
    std::uint32_t bytes = 0;
    REQUIRE(xc_borrow(c, &start, &bytes) == OK && c->current != before);
    const std::vector<char> image(static_cast<const char*>(start), static_cast<const char*>(start) + bytes);
    xc_resize(c, describe<decltype(World::scores)>(), &root_of(c).scores, 100);
    REQUIRE(xc_borrow(c, &start, &bytes) == code(XErrc::over_limit) && bytes > 400);
    xc_set_limit(c, 1000);
    REQUIRE(xc_borrow(c, &start, &bytes) == OK);
    REQUIRE(xc_load(c, image.data(), length_of({image.data(), image.size()}), 0, 1000) == OK && root_of(c).tick == 5);
    REQUIRE(xc_load(c, image.data(), 31, 0, 1000) == code(XErrc::damaged));

    const XMessage* const message = world_message();
    char hello[256];
    std::uint32_t size = sizeof(hello);
    std::uint8_t different = 1;
    REQUIRE(xc_hello(&message, 1, hello, &size) == OK && std::string_view(hello, size) == xbuffer::handshake_hello<World>());
    REQUIRE(xc_check_hello(&message, 1, hello, size, &different) == OK && different == 0);

    // An address that is known to somebody after the buffer has gone.
    REQUIRE(xc_attach(c, world_message()) == OK);
    const std::uint32_t stamp = c->current;
    REQUIRE(xc_free(c) == OK);
    REQUIRE(c->enter == XC_GONE && c->current != stamp && c->first == nullptr && c->first_bytes == 0);
    XCtl* const next = xc_new(world_message(), 200);
    REQUIRE(next != c);   // somebody is still attached
    REQUIRE(xc_attach(c, world_message()) == code(XErrc::wrong_type));
    xc_detach(c);
    XCtl* const again = xc_new(world_message(), 200);
    REQUIRE(again == c && again->enter == XC_EMPTY && again->current != stamp);
    REQUIRE(xc_free(again) == OK && xc_free(next) == OK);
}

void test_one_message_with_cpp() {
    // Owned by C++.
    std::uint32_t old = 0;
    XCtl* c = nullptr;
    {
        xbuffer::XShared<World> world;
        c = static_cast<XCtl*>(world.address());
        REQUIRE(xc_attach(c, world_message()) == OK);
        (*world)->tick = 7;
        REQUIRE(root_of(c).tick == 7);
        push<Unit>(c, root_of(c).units)->id = 3;
        World& root = **world;
        REQUIRE((*world)[root.units].size() == 1 && (*world)[root.units][0].id == 3 && (*world)[root.units][0].hp == 100);
        REQUIRE(XBuffer<World>::from(c) == &*world);
        old = c->current;
        REQUIRE(bool(world->borrow()));
        REQUIRE(c->current != old);
        old = c->current;
        c->version ^= 1;
        REQUIRE(xc_attach(c, world_message()) == XC_OTHER_LIBRARY && XBuffer<World>::from(c) == nullptr);
        c->version ^= 1;
    }
    REQUIRE(c->current != old && c->enter == XC_GONE && XBuffer<World>::from(c) == nullptr);
    xc_detach(c);

    // Owned by the other side.
    c = xc_new(world_message(), 1000);
    XBuffer<World>* const world = XBuffer<World>::from(c);
    REQUIRE(world != nullptr && world->limit() == 1000);
    (*world)[(*world)->lines].emplace_back("from C++, long enough for a block");
    REQUIRE(size_of(root_of(c).lines) == 1);
    REQUIRE(XBuffer<World>::from(nullptr) == nullptr && xc_free(c) == OK);
}

// ---------------------------------------------------------------- what the checks find

void test_checks() {
    XCtl* const c = xc_new(world_message(), 10000);
    std::uint32_t why = 0;
    World& root = root_of(c);
    REQUIRE(xc_look(c, &root, 8, c->current, &why) == c->current);   // without checks only rule 1
    REQUIRE(xc_look(c, &root, 8, c->current - 1, &why) == 0 && why == XC_ENDED);

    REQUIRE(xc_start_checks(c) == OK && xc_start_checks(c) == OK);
    xc_stop_checks(c);   // there is still one
    REQUIRE(c->stamp == 0);
    std::uint32_t root_view = xc_look(c, &root, 8, c->current, &why);
    REQUIRE(root_view != 0);
    for (int i = 0; i != 4; ++i) {
        push<Unit>(c, root.units);
    }
    Unit* const units = elements_of<Unit>(c, root.units);
    const std::uint32_t unit_view = xc_look(c, &root.units, 8, root_view, &why);
    xc_erase(c, describe<decltype(root.units)>(), &root.units, 2, 1);
    REQUIRE(xc_look(c, units + 1, 4, unit_view, &why) != 0);   // in front of the one that has gone
    REQUIRE(xc_look(c, units + 2, 4, unit_view, &why) == 0 && why == XC_ELEMENT_ENDED);
    REQUIRE(xc_look(c, units + 3, 4, unit_view, &why) == 0 && why == XC_ELEMENT_ENDED);
    const std::uint32_t new_view = xc_look(c, &root.units, 8, root_view, &why);
    REQUIRE(new_view != 0 && new_view != unit_view && xc_look(c, units + 2, 4, new_view, &why) != 0);

    XBuffer<World>& same = *XBuffer<World>::from(c);   // what C++ removes
    same[same->units].erase(same[same->units].begin());
    REQUIRE(xc_look(c, units + 1, 4, new_view, &why) == 0 && why == XC_ELEMENT_ENDED);

    REQUIRE(bool(same.tidy()));
    REQUIRE(xc_look(c, &root, 8, root_view, &why) == 0 && why == XC_ENDED);
    root_view = xc_look(c, &root_of(c), 8, c->current, &why);
    REQUIRE(root_view != 0);
    xc_stop_checks(c);
    REQUIRE(c->stamp == c->current && xc_free(c) == OK);

    // The owner gives the message back while somebody checks it.
    xbuffer::XShared<World>* const shared = new xbuffer::XShared<World>;
    XCtl* const theirs = static_cast<XCtl*>(shared->address());
    REQUIRE(xc_attach(theirs, world_message()) == OK && xc_start_checks(theirs) == OK);
    root_view = xc_look(theirs, &root_of(theirs), 8, theirs->current, &why);
    delete shared;
    REQUIRE(xc_look(theirs, nullptr, 8, root_view, &why) == 0 && why == XC_ENDED);
    xc_stop_checks(theirs);
    xc_detach(theirs);
}

// ---------------------------------------------------------------- transactions and deltas

void test_transactions() {
    XCtl* const c = xc_new(world_message(), 1u << 20);
    XSender* const sender = xc_new_sender();
    alignas(8) char memory[XC_TRANSACTION];
    XFrame frame;
    XSaved saved;
    REQUIRE(xc_whole(sender, &frame) == code(XErrc::need_whole));

    // In an empty buffer, and in one with more lines than the object has bits for.
    REQUIRE(xc_begin_transaction(c, sender, memory, &saved) == OK && xc_free_sender(sender) == code(XErrc::busy));
    root_of(c).tick = 1;
    REQUIRE(xc_end_transaction(memory, 0) == code(XErrc::refused) && root_of(c).tick == 0);
    constexpr std::uint32_t MANY = 100'000;
    xc_resize(c, describe<decltype(World::scores)>(), &root_of(c).scores, MANY);
    REQUIRE(xc_next(sender, c, &frame) == OK && frame.whole != 0 && frame.empty == 0);
    REQUIRE(xc_next(sender, c, &frame) == OK && frame.whole == 0 && frame.empty != 0);
    REQUIRE(xc_begin_transaction(c, sender, memory, &saved) == OK);
    elements_of<std::int32_t>(c, root_of(c).scores)[MANY - 1] = 5;
    REQUIRE(xc_end_transaction(memory, 0) == code(XErrc::refused));
    REQUIRE(elements_of<std::int32_t>(c, root_of(c).scores)[MANY - 1] == 0);
    REQUIRE(xc_next(sender, c, &frame) == OK && frame.empty != 0);
    REQUIRE(xc_begin_transaction(c, sender, memory, &saved) == OK);
    elements_of<std::int32_t>(c, root_of(c).scores)[MANY - 1] = 5;
    if (saved.lines != nullptr) {
        REQUIRE(saved.bytes == xc_size(c) && (saved.lines[0] & 1) != 0 && saved.lines[saved.bytes / 4096] != 0);
    }
    REQUIRE(xc_end_transaction(memory, 1) == OK);
    REQUIRE(xc_next(sender, c, &frame) == OK && frame.empty == 0 && frame.whole == 0 && frame.bytes < 32);

    // C++ comes in and names nothing.
    XBuffer<World>& same = *XBuffer<World>::from(c);
    REQUIRE(xc_begin_transaction(c, nullptr, memory, &saved) == OK);
    elements_of<std::int32_t>(c, root_of(c).scores)[1] = 6;
    same[same->scores][2] = 7;
    REQUIRE(xbuffer::transact(same, [](const World&, xbuffer::XWriter&) { return true; }).code() == XErrc::busy);
    elements_of<std::int32_t>(c, root_of(c).scores)[3] = 8;
    REQUIRE(xc_end_transaction(memory, 0) == code(XErrc::refused));
    for (int i = 1; i != 4; ++i) {
        REQUIRE(std::as_const(same)[std::as_const(same)->scores][static_cast<std::uint32_t>(i)] == 0);
    }
    // The other way round.
    const xbuffer::XStatus refused = xbuffer::transact(same, [&](const World&, xbuffer::XWriter&) {
        REQUIRE(xc_begin_transaction(c, nullptr, memory, &saved) == code(XErrc::busy));
        root_of(c).tick = 9;
        elements_of<std::int32_t>(c, root_of(c).scores)[4] = 9;
        return false;
    });
    REQUIRE(refused.code() == XErrc::refused);
    REQUIRE(root_of(c).tick == 0 && elements_of<std::int32_t>(c, root_of(c).scores)[4] == 0);

    // Over the limit: the transaction is undone, a frame of next() counts.
    xc_set_limit(c, 500'000);
    REQUIRE(xc_next(sender, c, &frame) == OK);
    REQUIRE(xc_begin_transaction(c, sender, memory, &saved) == OK);
    xc_resize(c, describe<decltype(World::scores)>(), &root_of(c).scores, 2 * MANY);
    REQUIRE(xc_end_transaction(memory, 1) == code(XErrc::over_limit) && size_of(root_of(c).scores) == MANY);
    root_of(c).tick = 3;
    xc_set_limit(c, 1000);
    REQUIRE(xc_next(sender, c, &frame) == code(XErrc::over_limit) && frame.bytes != 0 && frame.empty == 0);
    REQUIRE(xc_next(sender, c, &frame) == code(XErrc::over_limit) && frame.empty != 0);
    REQUIRE(xc_free_sender(sender) == OK && xc_free_sender(nullptr) == OK && xc_free(c) == OK);
}

}  // namespace

int main(int argc, char** argv) {
    REQUIRE(xc_abi() >> 32 == XC_INTERFACE);
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 3000;
    test_life();
    test_one_message_with_cpp();
    test_checks();
    test_transactions();
    test_same_changes(false, rounds);
    test_same_changes(true, rounds);
    std::printf("test_native_core: passed\n");
    return 0;
}
