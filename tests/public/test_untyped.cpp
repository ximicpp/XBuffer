// The functions of xbuffer/ext/untyped.hpp and untyped_content.hpp against those that know the C++ type. Every change is made
// twice: in one buffer by the container, in another one through the description of its type. Both images have to be the same,
// byte for byte, and so do the tables that the two are based on, and what they say about damaged messages.
//
//   test_untyped [SEED [ROUNDS]]     best with the address and undefined behaviour sanitizers
#include "../format/random_messages.hpp"
#include "game.hpp"
#include "support.hpp"

#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/untyped_content.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <memory>
#include <span>
#include <thread>
#include <vector>

namespace sample {

using xbuffer::XMap;
using xbuffer::XOptional;
using xbuffer::XString;
using xbuffer::XVector;

struct Point {
    float x = 1;
    float y;
    bool seen;
    bool known;
    std::array<std::uint8_t, 2> reserved;
};
struct Item {
    std::uint32_t id;
    std::int32_t count = 1;
    XString name;
    XVector<std::uint32_t> marks;
    XOptional<std::int32_t> price;
    std::array<Point, 2> corners;
};
struct Wide {
    std::array<XString, 40> names;
    std::uint64_t id;
};
template <int>
struct All {
    std::uint32_t kind = 7;
    XString text;
    XVector<std::uint16_t> steps;
    XVector<Point> points;
    XVector<Item> items;
    XVector<Wide> wide;
    XVector<XString> lines;
    XVector<XVector<std::uint8_t>> rows;
    XMap<std::uint32_t, Item> bag;
    XMap<XString, std::int32_t> notes;
    XMap<XString, Item> named;
    XMap<std::int16_t, std::int64_t> counts;  // padding between key and value
    XMap<std::uint8_t, XString> small;
    XMap<std::int64_t, XVector<Point>> ways;
    XOptional<Item> item;
    XOptional<Item> before;
    XOptional<Point> point;
    XOptional<XString> title;
    std::array<Item, 2> pair;
    std::array<Item, 2> other;
    std::uint32_t last;
};

struct First {
    std::uint32_t id;
    xbuffer::XSpare<4> spare;
};
struct Second {
    std::uint32_t id;
    std::uint32_t level;
};

}  // namespace sample

XBUFFER_RECORD(sample::Point, x, y, seen, known, reserved)
XBUFFER_RECORD(sample::Item, id, count, name, marks, price, corners)
XBUFFER_RECORD(sample::Wide, names, id)
XBUFFER_RECORD(sample::All<0>, kind, text, steps, points, items, wide, lines, rows, bag, notes, named, counts, small, ways, item,
               before, point, title, pair, other, last)
XBUFFER_RECORD(sample::All<1>, kind, text, steps, points, items, wide, lines, rows, bag, notes, named, counts, small, ways, item,
               before, point, title, pair, other, last)
XBUFFER_MESSAGE(sample::All<0>, "sample.All")
XBUFFER_CLIENT_MESSAGE(sample::All<1>, "sample.AllForPlayers")
XBUFFER_RECORD(sample::First, id, spare)
XBUFFER_RECORD(sample::Second, id, level)
XBUFFER_EVOLVES(sample::Second, sample::First)
XBUFFER_MESSAGE(sample::Second, "sample.Evolved")

namespace {

using namespace xbuffer::image;
using test::Random;
using checker::random_text;
using xbuffer::XBuffer;
using xbuffer::XBytes;
using xbuffer::XErrc;
using xbuffer::XMap;
using xbuffer::XOptional;
using xbuffer::XString;
using xbuffer::XVector;

// ---------------------------------------------------------------- types made at run time

// The type T as another language describes it: nothing in it points to what the compiler has made.
template <class T>
const MadeType& made() {
    static const MadeType* const result = [] {
        Type type = type_of<T>();
        const std::byte* start = nullptr;
        if constexpr (type_of<T>().kind == Kind::record) {
            static std::vector<Field> fields;
            Record<T>::each([]<class V>(Member<V> member) { fields.push_back({member.name, member.offset, &made<V>().type}); });
            type.fields = fields.data();
            if constexpr (!std::is_void_v<VersionBefore<T>>) {
                type.evolves_from = &made<VersionBefore<T>>().type;
            }
            start = bytes_at(&NewValue<T>::VALUE);
        } else if constexpr (type_of<T>().has_element()) {
            type.element = &made<typename Container<T>::element>().type;
            if constexpr (type_of<T>().has_value()) {
                type.value = &made<typename Container<T>::value>().type;
            }
        }
        return &make_type(type, start);
    }();
    return *result;
}
template <class T>
const Table& made_message() {
    static const Table* const result = &make_message({message_of<T>().name, &made<T>().type, message_of<T>().to_players});
    return *result;
}

void compare(const Table& a, const Table& b) {
    EXPECT(a.size == b.size && a.signpost == b.signpost && a.first_count == b.first_count);
    REQUIRE(a.slot_count == b.slot_count && a.gap_count == b.gap_count && a.flag_count == b.flag_count);
    for (std::uint32_t i = 0; i != a.slot_count; ++i) {
        const Slot &x = a.slots[i], &y = b.slots[i];
        EXPECT(x.offset == y.offset && x.stride == y.stride && x.text == y.text && x.sorted == y.sorted && x.plain == y.plain);
        EXPECT(x.key->kind == y.key->kind && x.key->size == y.key->size && (x.key == &NO_KEY) == (y.key == &NO_KEY));
        compare(*x.element, *y.element);
    }
    for (std::uint32_t i = 0; i != a.gap_count; ++i) {
        EXPECT(a.gaps[i].offset == b.gaps[i].offset && a.gaps[i].size == b.gaps[i].size);
    }
    for (std::uint32_t i = 0; i != a.flag_count; ++i) {
        const Flag &x = a.flags[i], &y = b.flags[i];
        EXPECT(x.offset == y.offset && x.count == y.count && x.value == y.value && x.rest == y.rest);
    }
}
template <class T>
void compare_message() {
    const Table &by_compiler = MessageLayout<T>::TABLE, &by_description = made_message<T>();
    compare(by_compiler, by_description);
    EXPECT(by_compiler.fingerprint == by_description.fingerprint);
    EXPECT(by_compiler.message->name == by_description.message->name);
    EXPECT(std::memcmp(by_compiler.empty, by_description.empty, root_end(by_compiler)) == 0);
}

// ---------------------------------------------------------------- one change, in two ways

struct Typed {
    template <class T>
    static T& add(XVector<T>& list) {
        return list.emplace_back();
    }
    template <class T>
    static T& add_at(XVector<T>& list, std::uint32_t index) {
        if constexpr (std::is_trivially_copyable_v<T>) {
            return *list.insert(list.begin() + index, T{});
        } else {
            return *list.emplace(list.begin() + index);
        }
    }
    template <class T>
    static void erase(XVector<T>& list, std::uint32_t index, std::uint32_t count) {
        if (count == 1) {
            list.erase(list.begin() + index);
        } else {
            list.erase(list.begin() + index, list.begin() + index + count);
        }
    }
    template <class T>
    static void erase_marked(XVector<T>& list, const std::vector<std::uint64_t>& gone) {
        std::uint32_t i = 0;
        erase_if(list, [&](const T&) {
            const std::uint32_t index = i++;
            return (gone[index / 64] >> index % 64 & 1) != 0;
        });
    }
    template <class T>
    static void resize(XVector<T>& list, std::uint32_t count) {
        list.resize(count);
    }
    template <class C>
    static void clear(C& container) {
        container.clear();
    }
    template <class C>
    static void reserve(C& container, std::uint32_t count) {
        container.reserve(count);
    }
    template <class T>
    static void append(XVector<T>& list, std::span<const T> elements) {
        list.append(elements);
    }
    template <class T>
    static void assign(XVector<T>& list, std::span<const T> elements) {
        list.assign(elements);
    }
    template <class T>
    static void copy(T& to, const T& from) {
        to = from;
    }
    template <class K, class V, class Key>
    static V& at(XMap<K, V>& map, const Key& key) {
        return map[key];
    }
    template <class K, class V, class Key>
    static bool erase(XMap<K, V>& map, const Key& key) {
        return map.erase(key);
    }
    template <class T>
    static T& emplace(XOptional<T>& optional) {
        return optional.emplace();
    }
    template <class T>
    static void reset(XOptional<T>& optional) {
        optional.reset();
    }
};

struct Untyped {
    template <class C>
    static Head& head(C& container) {
        return *object_at<Head>(bytes_at(&container));
    }
    template <class C>
    static const MadeType& element() {
        return made_of(*made<C>().type.element);
    }
    template <class T>
    static T& add(XVector<T>& list) {
        return *object_at<T>(xbuffer::image::append(head(list), element<XVector<T>>()));
    }
    template <class T>
    static T& add_at(XVector<T>& list, std::uint32_t index) {
        return *object_at<T>(xbuffer::image::insert(head(list), element<XVector<T>>(), index));
    }
    template <class T>
    static void erase(XVector<T>& list, std::uint32_t index, std::uint32_t count) {
        xbuffer::image::erase(head(list), elements_of(made<XVector<T>>()), index, count);
    }
    template <class T>
    static void erase_marked(XVector<T>& list, const std::vector<std::uint64_t>& gone) {
        xbuffer::image::erase_marked(head(list), elements_of(made<XVector<T>>()), gone.data());
    }
    template <class T>
    static void resize(XVector<T>& list, std::uint32_t count) {
        xbuffer::image::resize(head(list), element<XVector<T>>(), count);
    }
    template <class C>
    static void clear(C& container) {
        xbuffer::image::clear(head(container), elements_of(made<C>()));
    }
    template <class T>
    static void reserve(XVector<T>& list, std::uint32_t count) {
        reserve_elements(head(list), elements_of(made<XVector<T>>()), count);
    }
    template <class K, class V>
    static void reserve(XMap<K, V>& map, std::uint32_t count) {
        reserve_entries(head(map), made<XMap<K, V>>(), count);
    }
    template <class T>
    static void append(XVector<T>& list, std::span<const T> elements) {
        append_block(head(list), elements_of(made<XVector<T>>()), elements.data(), elements.size());
    }
    template <class T>
    static void assign(XVector<T>& list, std::span<const T> elements) {
        assign_block(head(list), elements_of(made<XVector<T>>()), elements.data(), static_cast<std::uint32_t>(elements.size()));
    }
    template <class T>
    static void copy(T& to, const T& from) {
        xbuffer::image::assign(bytes_at(&to), bytes_at(&from), made<T>().type);
    }

    // What C# does itself, because it only reads.
    template <class M, class Key>
    static bool find(M& map, const Key& key, std::uint32_t& index) {
        const Table& entry = elements_of(made<M>());
        const auto order = [&](std::uint32_t i) {
            const std::byte* const stored = entry_at(head(map), entry, i);
            if constexpr (std::is_convertible_v<Key, std::string_view>) {
                return compare_texts(text_at(stored), key);
            } else {
                return compare_keys(*made<M>().type.element, stored, bytes_at(&key));
            }
        };
        std::uint32_t last = head(map).size;
        for (index = 0; index != last;) {
            const std::uint32_t middle = index + (last - index) / 2;
            order(middle) < 0 ? index = middle + 1 : last = middle;
        }
        return index != head(map).size && order(index) == 0;
    }
    template <class K, class V, class Key>
    static V& at(XMap<K, V>& map, const Key& key) {
        const MadeType& type = made<XMap<K, V>>();
        std::uint32_t index;
        std::byte* entry;
        if (find(map, key, index)) {
            entry = entry_at(head(map), type.entries, index);
        } else if constexpr (std::is_convertible_v<Key, std::string_view>) {
            const std::string_view text = key;
            entry = insert_entry(head(map), type, index, {bytes_at(text.data()), static_cast<std::uint32_t>(text.size())});
        } else {
            entry = insert_entry(head(map), type, index, {bytes_at(&key), sizeof(key)});
        }
        return *object_at<V>(entry + value_offset(type.type));
    }
    template <class K, class V, class Key>
    static bool erase(XMap<K, V>& map, const Key& key) {
        std::uint32_t index;
        if (!find(map, key, index)) {
            return false;
        }
        erase_entry(head(map), made<XMap<K, V>>(), index);
        return true;
    }
    template <class T>
    static T& emplace(XOptional<T>& optional) {
        return *object_at<T>(xbuffer::image::emplace(bytes_at(&optional), element<XOptional<T>>()));
    }
    template <class T>
    static void reset(XOptional<T>& optional) {
        xbuffer::image::reset(bytes_at(&optional), element<XOptional<T>>());
    }
};

// Draws the same numbers for both, so nothing here may depend on the way.
template <class How>
class Change {
public:
    Change(Random random, std::uint32_t keys) : mRandom(random), mKeys(keys) {}

    template <class M>
    void operator()(M& m) {
        switch (below(24)) {
            case 0: return fill(m.text);
            case 1: return change(m.steps);
            case 2: return change(m.points);
            case 3:
            case 4: return change(m.items);
            case 5: return change(m.wide);
            case 6: return change(m.lines);
            case 7: return change(m.rows);
            case 8:
            case 9:
            case 10: return change(m.bag, number());
            case 11: return change(m.notes, word());
            case 12:
            case 13: return change(m.named, word());
            case 14: return change(m.counts, static_cast<std::int16_t>(static_cast<int>(number()) - 50));
            case 15: return change(m.small, static_cast<std::uint8_t>(number()));
            case 16:
            case 17: return change(m.ways, static_cast<std::int64_t>(number()) - 50);
            case 18: return below(2) == 0 ? change(below(2) == 0 ? m.item : m.before) : How::copy(m.before, m.item);
            case 19: return change(m.point);
            case 20: return change(m.title);
            case 21: return fill(below(2) == 0 ? m.pair[below(2)] : m.other[below(2)]);
            case 22: return How::copy(m.pair[0], m.pair[1]);
            // From one container to another, and a part of a container to a place above it.
            default:
                if (m.items.size() != 0 && m.bag.size() != 0) {
                    switch (below(5)) {
                        case 0: return How::copy(m.pair[1], pick(m.items));
                        case 1: return How::copy(pick(m.items), (m.bag.begin() + below(m.bag.size()))->second);
                        case 2: return How::copy(m.pair, m.other);
                        case 3: return How::copy(m.pair[0].marks, m.items[0].marks);
                        default: return How::copy(pick(m.items), pick(m.items));
                    }
                }
        }
    }

private:
    std::uint32_t below(std::size_t n) { return static_cast<std::uint32_t>(mRandom() % n); }
    std::uint32_t number() { return below(mKeys); }
    std::string word() {
        std::string result = "n" + std::to_string(number());
        result += below(2) == 0 ? " with a longer name" : "";
        return result;
    }
    template <class T>
    T& pick(XVector<T>& list) {
        return list[below(list.size())];
    }

    template <class T>
        requires std::is_integral_v<T>
    void fill(T& value) {
        value = static_cast<T>(mRandom());
    }
    void fill(XString& text) { text = random_text(mRandom); }
    void fill(sample::Point& point) {
        point.y = static_cast<float>(below(100));
        point.seen = below(2) != 0;
        point.known = below(2) != 0;
    }
    void fill(sample::Item& item) {
        fill(item.id);
        fill(item.name);
        for (std::uint32_t n = below(6); n != 0; --n) {
            fill(How::add(item.marks));
        }
        if (below(2) != 0) {
            fill(How::emplace(item.price));
        } else {
            How::reset(item.price);
        }
        fill(item.corners[1]);
    }
    void fill(sample::Wide& wide) {
        for (std::uint32_t n = below(8); n != 0; --n) {
            fill(wide.names[below(40)]);
        }
    }
    template <class T>
    void fill(XVector<T>& list) {
        for (std::uint32_t n = below(8); n != 0; --n) {
            fill(How::add(list));
        }
    }

    template <class T>
    void change(XVector<T>& list) {
        const std::uint32_t size = list.size();
        switch (const std::uint32_t operation = below(18)) {
            case 0:
            case 1:
            case 2:
                for (std::uint32_t n = below(20); n != 0; --n) {
                    fill(How::add(list));
                }
                return;
            case 3:
            case 4: return fill(How::add_at(list, below(size + 1)));
            case 5:
            case 6: return size != 0 ? How::erase(list, below(size), 1) : void();
            case 7: {
                const std::uint32_t index = below(size + 1);
                return How::erase(list, index, below(size - index + 1));
            }
            case 8: return How::resize(list, below(60));
            case 9: return How::reserve(list, below(100));
            case 10: return below(4) == 0 ? How::clear(list) : void();
            case 11: {
                std::vector<std::uint64_t> gone(size / 64 + 1);
                std::generate(gone.begin(), gone.end(), std::ref(mRandom));
                return How::erase_marked(list, gone);
            }
            case 12: return size != 0 ? How::copy(pick(list), pick(list)) : void();
            case 13: return size != 0 ? fill(pick(list)) : void();
            default:
                if constexpr (std::is_trivially_copyable_v<T>) {
                    // From outside, or a part of the list itself.
                    std::vector<T> more(below(3) == 0 ? 0 : below(50));
                    std::for_each(more.begin(), more.end(), [&](T& element) { fill(element); });
                    std::span<const T> elements = more;
                    if (size != 0 && size < 2000 && below(2) == 0) {
                        const std::uint32_t index = below(size);
                        elements = std::span<const T>(list.data() + index, below(size - index + 1));
                    }
                    operation < 16 ? How::append(list, elements) : How::assign(list, elements);
                }
        }
    }
    template <class K, class V, class Key>
    void change(XMap<K, V>& map, const Key& key) {
        switch (below(12)) {
            case 0: return static_cast<void>(How::erase(map, key));
            case 1:
                for (std::uint32_t n = 0; n != 4 && map.size() != 0; ++n) {   // entries that are there
                    if constexpr (std::is_same_v<K, XString>) {
                        const std::string there((map.begin() + below(map.size()))->first);
                        EXPECT(How::erase(map, there));
                    } else {
                        const K there = (map.begin() + below(map.size()))->first;
                        EXPECT(How::erase(map, there));
                    }
                }
                return;
            case 2: return below(12) == 0 ? How::clear(map) : void();
            case 3: return below(3) == 0 ? How::reserve(map, below(150)) : void();
            case 4:
                // In ascending order, as a program fills a map for the first time.
                if constexpr (!std::is_same_v<K, XString>) {
                    if (below(2) == 0) {
                        How::clear(map);
                    }
                    for (std::uint32_t n = 0, count = below(300); n != count; ++n) {
                        fill(How::at(map, static_cast<K>(static_cast<std::uint32_t>(key) + n)));
                    }
                }
                return;
            default: return fill(How::at(map, key));
        }
    }
    template <class T>
    void change(XOptional<T>& optional) {
        below(3) == 0 ? How::reset(optional) : fill(How::emplace(optional));
    }

    Random mRandom;
    std::uint32_t mKeys;
};

// The image with zeros in all bytes that are not in use. In a block that was given up there can be the distance to a place on
// the heap, which is never the same twice; messages for players have zeros there themselves.
class InUse {
public:
    InUse(XBytes image, const Table& table) : mFrom(image.data()), bytes(image.size()) {
        if (image.empty()) {
            return;   // the content is in pieces
        }
        keep(mFrom, root_end(table));
        content(mFrom + sizeof(Header), 1, table);
    }

    const std::byte* const mFrom;
    std::vector<std::byte> bytes;

private:
    void keep(const std::byte* from, std::size_t size) {
        REQUIRE(from >= mFrom && size <= bytes.size() - static_cast<std::size_t>(from - mFrom));
        std::copy_n(from, size, bytes.begin() + (from - mFrom));
    }
    void content(const std::byte* element, std::uint32_t count, const Table& table) {
        for (; count != 0; --count, element += table.size) {
            for (const Slot& slot : std::span(table.slots, table.slot_count)) {
                const Head& head = *object_at<Head>(element + slot.offset);
                if (!head.in_block()) {
                    continue;
                }
                const std::byte* const data = head.data();
                if (head.has_room()) {
                    const std::uint32_t signs = has_signs(head) ? head.size * slot.element->signpost : 0;
                    keep(data - sizeof(Room) - signs, sizeof(Room) + signs);
                }
                keep(data, std::size_t{head.size} * slot.stride);
                content(data, head.size, *slot.element);
            }
        }
    }
};

// The image after each step, and at last the packed message. In a thread of its own: a thread keeps memory for its next
// edit(), and where the blocks of a message lie depends on how much that is.
template <class How, class M>
std::vector<std::vector<std::byte>> images(std::uint64_t seed, int steps) {
    std::vector<std::vector<std::byte>> result;
    std::thread([&] {
        const Table& table = made_message<M>();
        Random random(seed);
        const std::uint32_t keys = random() % 2 == 0 ? 30 : 400;
        XBuffer<M> buffer;
        for (int step = 0; step != steps; ++step) {
            const std::uint64_t changes = 1 + random() % 4;
            EXPECT(buffer.edit([&](M& m) {
                for (std::uint64_t i = 0; i != changes; ++i) {
                    Change<How>(Random(random()), keys)(m);
                }
            }));
            const XBytes image = random() % 16 == 0 ? XBytes(buffer.borrow()) : bytes_of(buffer_of(buffer));
            if (!image.empty() && table.message->to_players) {
                result.emplace_back(image.data(), image.data() + image.size());
            } else {
                result.push_back(InUse(image, table).bytes);
            }
            if (!image.empty()) {
                EXPECT(inspect(image, table, Care::sound, MAX_USED) == XErrc::ok);
            }
        }
        EXPECT(buffer.pack(result.emplace_back()));
        EXPECT(inspect(result.back(), table, Care::content, MAX_USED) == XErrc::ok);
    }).join();
    return result;
}
template <class M>
void changes(std::uint64_t seed, int steps) {
    const auto by_container = images<Typed, M>(seed, steps);
    const auto by_description = images<Untyped, M>(seed, steps);
    const auto [a, b] = std::mismatch(by_container.begin(), by_container.end(), by_description.begin(), by_description.end());
    const auto step = std::to_string(a - by_container.begin());
    EXPECT_THAT(a == by_container.end() && b == by_description.end(), "seed " + std::to_string(seed) + ", step " + step);
}

// ---------------------------------------------------------------- messages from outside

bool packs_to(const Buffer& buffer, const std::string& message) {
    std::string packed(message.size(), '\0');
    const xbuffer::XWire wire = pack_into(buffer, reinterpret_cast<std::byte*>(packed.data()), packed.size());
    return wire && wire.size() == message.size() && packed == message;
}
void receiving(Random& random, int messages) {
    using Unit = game::Unit<game::Lib>;
    const checker::Message type = game::unit_type();
    const Table& table = made_message<Unit>();
    const xbuffer::XReceiver<xbuffer::XLink::untrusted> untrusted(std::size_t{1} << 26);
    XBuffer<Unit> a;
    Buffer b(table, MAX_USED);
    int refused = 0;
    for (int i = 0; i != messages && test::gFailures == 0; ++i) {
        const checker::Value content = checker::random_value(*type.root, random, 5);
        const std::string message = checker::pack(type, table.fingerprint, content);
        const checker::Result right = checker::check_compact(type, table.fingerprint, message);
        for (int k = 0; k != 24; ++k) {
            test::gWhere = "message " + std::to_string(i) + ", damage " + std::to_string(k);
            std::string damaged = message;
            if (k != 0) {
                checker::damage(damaged, right.spots, random);
            }
            const std::unique_ptr<std::byte[]> exact(new std::byte[damaged.size()]);   // so that a sanitizer sees its end
            std::memcpy(exact.get(), damaged.data(), damaged.size());
            const XBytes bytes(exact.get(), damaged.size());
            const XErrc expected = untrusted.load(a, bytes).code();
            refused += expected != XErrc::ok;
            EXPECT(load(b, bytes, Care::content, untrusted.limit()) == expected);
            Buffer memory(table, MAX_USED), c(table, MAX_USED);
            Incoming incoming{Buffer(table, untrusted.limit())};
            EXPECT(prepare(incoming, memory, bytes.size()) == XErrc::ok);
            std::memcpy(incoming.memory.data, bytes.data(), bytes.size());
            EXPECT(commit(incoming, c, bytes.size(), Care::content) == expected);
            if (expected == XErrc::ok) {
                EXPECT(packs_to(b, damaged) && packs_to(c, damaged));
            }
        }
    }
    EXPECT(refused > messages);
}

// An image from a program without XBUFFER_CLIENT_MESSAGE: there are bytes in it that no player may get.
[[maybe_unused]] void receiving_unmarked(Random& random, int messages) {
    using Unit = game::Unit<game::Marked>;
    const checker::Message type = game::unit_type();
    const Table& table = made_message<Unit>();
    const xbuffer::XReceiver<xbuffer::XLink::trusted> trusted(std::size_t{1} << 26);
    XBuffer<Unit> a;
    Buffer b(table, MAX_USED);
    for (int i = 0; i != messages && test::gFailures == 0; ++i) {
        test::gWhere = "unmarked message " + std::to_string(i);
        const std::string message = checker::pack(type, table.fingerprint, checker::random_value(*type.root, random, 5));
        std::string image = message + std::string(8, 'x');   // a block that is not in use
        Header header = load<Header>(bytes_at(image.data()));
        header.flags = 0;
        header.used += 8;
        header.dead = 8;
        store(bytes_at(image.data()), header);
        const XBytes bytes(bytes_at(image.data()), image.size());
        EXPECT(bool(trusted.load(a, bytes)));
        EXPECT(load(b, bytes, i % 2 != 0 ? Care::header : Care::sound, trusted.limit()) == XErrc::ok);
        const auto text_of = [](XBytes all) { return std::string(reinterpret_cast<const char*>(all.data()), all.size()); };
        const std::string loaded = text_of(bytes_of(b));
        EXPECT(loaded == text_of(bytes_of(buffer_of(a))));
        EXPECT(loaded.find(std::string(8, 'x')) == std::string::npos && flags_at(bytes_of(b).data()) == CLEAN);
        EXPECT(packs_to(b, message));
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t seed = test::argument(argc, argv, 1, 1);
    const int rounds = static_cast<int>(test::argument(argc, argv, 2, 12));
    compare_message<sample::All<0>>();
    compare_message<sample::All<1>>();
    compare_message<sample::Second>();
    compare_message<game::Unit<game::Lib>>();
    compare_message<game::Unit<game::Marked>>();
    Random random(seed);
    for (int i = 0; i != rounds && test::gFailures == 0; ++i) {
        changes<sample::All<0>>(random(), 400);
        changes<sample::All<1>>(random(), 400);
    }
    receiving(random, 4 * rounds);
    if constexpr (std::endian::native == std::endian::little) {   // image::load() for a table does not convert a message
        receiving_unmarked(random, 4 * rounds);
    }
    static_assert(sizeof(sample::All<0>) % 8 != 0);   // there are bytes between the root and the first block
    return test::finish("test_untyped");
}
