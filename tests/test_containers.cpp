// What every program uses: strings, vectors, sets, maps, and records inside them, through changes in place, growth,
// save and load; iterators; corrupt heads; and a buffer before and after it has a root.
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <ranges>
#include <set>
#include <span>
#include <string>

#include "../xbuffer.hpp"
#include "raw_root.hpp"           // load_raw, raw_root (tests/support)
#include "xbuffer_compactor.hpp"  // the tests' oracle (tests/support)

using namespace xbuffer;

// With reflection a record may have a constructor that takes an allocator; a field list needs an aggregate.
struct Skill {
#if XBUFFER_SCHEMA_REFLECTION
    template <typename Allocator>
    Skill(Allocator allocator) : name(allocator), levels(allocator) {}
#endif
    std::int32_t id{0};
    XString name;
    XVector<std::int32_t> levels;
};
struct Lists {
#if XBUFFER_SCHEMA_REFLECTION
    template <typename Allocator>
    Lists(Allocator allocator) : owner(allocator), scores(allocator), tags(allocator), skills(allocator) {}
#endif
    XString owner;
    XVector<std::int32_t> scores;
    XVector<XString> tags;
    XVector<Skill> skills;
};
struct Keyed {
#if XBUFFER_SCHEMA_REFLECTION
    template <typename Allocator>
    Keyed(Allocator allocator) : ids(allocator), names(allocator), by_id(allocator), by_name(allocator) {}
#endif
    XSet<std::int32_t> ids;
    XSet<XString> names;
    XMap<std::int32_t, XString> by_id;
    XMap<XString, std::int32_t> by_name;
};
#if !XBUFFER_SCHEMA_REFLECTION
XBUFFER_RECORD_DERIVED(Skill, (), id, name, levels)
XBUFFER_RECORD_DERIVED(Lists, (), owner, scores, tags, skills)
XBUFFER_RECORD_DERIVED(Keyed, (), ids, names, by_id, by_name)
#endif

struct Numbers {
    std::int32_t a;
    double b;
    float c;
    char d;
    bool e;
};
struct Address {
    XString city, street;
};
struct Person {
    std::int32_t id;
    Numbers numbers;
    Address home, work;  // records with strings, directly in a record
    XVector<Skill> skills;
    XMap<XString, std::int32_t> ranks;
};
struct Town {
    XString name;
    XVector<Person> people;
};
XBUFFER_RECORD_DERIVED(Numbers, (), a, b, c, d, e)
XBUFFER_RECORD_DERIVED(Address, (), city, street)
XBUFFER_RECORD_DERIVED(Person, (), id, numbers, home, work, skills, ranks)
XBUFFER_RECORD_DERIVED(Town, (), name, people)

struct FirstBlocks {
    XVector<std::uint8_t> bytes;
    XVector<std::uint16_t> shorts;
    XVector<float> floats;
    XVector<std::uint64_t> wides;
    XVector<XString> strings;
    XVector<int> exact;
};
XBUFFER_RECORD_DERIVED(FirstBlocks, (), bytes, shorts, floats, wides, strings, exact)
XBUFFER_REGISTER_SCHEMA_NAME(Lists, "test.containers.Lists")
XBUFFER_REGISTER_SCHEMA_NAME(Keyed, "test.containers.Keyed")
XBUFFER_REGISTER_SCHEMA_NAME(Town, "test.containers.Town")

static_assert(sizeof(XString) == 12 && sizeof(XVector<int>) == 12 && sizeof(XSet<int>) == 12 &&
              sizeof(XMap<int, int>) == 12);
static_assert(is_byte_copy_safe_v<Lists> && is_byte_copy_safe_v<Keyed> && is_byte_copy_safe_v<Town>);

// Iterators are a contiguous iterator class, not T*: operator* returns T&, so loops over them are vectorized like
// loops over std::vector.
using Iterator = XVector<int>::iterator;
using ConstIterator = XVector<int>::const_iterator;
static_assert(std::contiguous_iterator<Iterator> && std::contiguous_iterator<ConstIterator>);
static_assert(std::contiguous_iterator<XSet<int>::const_iterator> && std::contiguous_iterator<XMap<int, int>::iterator>);
static_assert(std::ranges::contiguous_range<XVector<int>> && std::ranges::contiguous_range<const XMap<int, int>>);
static_assert(std::is_convertible_v<Iterator, ConstIterator> && !std::is_convertible_v<ConstIterator, Iterator>);
static_assert(std::is_same_v<decltype(*std::declval<Iterator>()), int&>);
static_assert(std::is_same_v<decltype(*std::declval<ConstIterator>()), const int&>);
static_assert(sizeof(Iterator) == sizeof(int*) && std::is_trivially_copyable_v<Iterator>);

namespace {
template <class Error = XException, class Operation>
bool throws(Operation&& operation) {
    try {
        operation();
    } catch (const Error&) {
        return true;
    }
    return false;
}

// `check` holds for the root itself, for what a receiver loads (checked and unchecked), and for a copy member by member.
template <class T, class Check>
void every_way(XUntypedBuffer& buffer, Check check) {
    check(buffer.root<T>());
    auto unchecked = xbuffer_test::load_raw(buffer.save());
    check(xbuffer_test::raw_root<T>(unchecked));
    check(XBuffer<T>::load(buffer.save_verified<T>()).plain_root());
    XUntypedBuffer compacted = XCompactor::compact<T>(buffer);
    assert(compacted.stats().used_size <= buffer.stats().used_size);
    check(compacted.root<T>());
}

void lists() {
    XUntypedBuffer buffer(65536);
    auto& root = *buffer.make<Lists>();
    root.owner = "owner";
    root.scores.push_back(10);
    root.scores.push_back(20);
    root.scores.resize(4, 99);
    for (auto& score : root.scores) score += 1;
    root.scores.pop_back();
    root.scores.erase(root.scores.begin());
    root.tags.push_back("alpha");
    root.tags.push_back("gamma");
    root.tags.insert(root.tags.begin() + 1, "beta");
    root.tags.erase(root.tags.begin());
    root.tags[1] = "a tag longer than the inline limit";
    for (int i = 0; i < 26; ++i) {
        auto& skill = root.skills.emplace_back(
#if XBUFFER_SCHEMA_REFLECTION
            buffer.allocator<char>()
#endif
        );
        skill.id = 100 + i;
        skill.name = "skill " + std::to_string(i);
        skill.levels.push_back(i);
    }
    every_way<Lists>(buffer, [](const Lists& r) {
        assert(r.owner == "owner" && std::ranges::equal(r.scores, std::array{21, 100}));
        assert(r.tags.size() == 2 && r.tags[0] == "beta" && r.tags[1] == "a tag longer than the inline limit");
        assert(r.skills.size() == 26 && r.skills[25].id == 125 && r.skills[25].name == "skill 25");
        assert(r.skills[0].name == "skill 0" && r.skills[7].levels[0] == 7);
    });
    root.scores.clear();
    assert(root.scores.empty() && root.scores.begin() == root.scores.end());
    root.scores.push_back(5);
    assert(root.scores.size() == 1 && root.scores[0] == 5);
    // One of its own elements, which moves when the vector grows.
    for (std::uint32_t i = 0; i < 300; ++i) root.tags.push_back(root.tags[i]);
    for (std::uint32_t i = 0; i < 302; ++i) assert(root.tags[i] == root.tags[i % 2]);
}

void sets_and_maps() {
    XUntypedBuffer buffer(16384);
    auto& root = *buffer.make<Keyed>();
    for (int id : {4, 2, 9, 2}) root.ids.insert(id);
    for (const char* name : {"charlie", "alpha", "bravo", "alpha"}) root.names.emplace(name);
    root.by_id.emplace(7, "seven");
    root.by_id.emplace(3, "three");
    root.by_id[5] = "five";
    root.by_id.insert_or_assign(5, "FIVE");
    root.by_name["delta"] = 4;
    root.by_name["beta"] = 2;
    root.by_name["alpha"] = 1;
    root.by_name.insert_or_assign("beta", 22);
    root.by_name.find("alpha")->second = 11;
    root.by_name["gone"] = 0;
    root.by_name.erase("gone");
    every_way<Keyed>(buffer, [](const Keyed& r) {
        assert(std::ranges::equal(r.ids, std::array{2, 4, 9}) && r.ids.find(3) == r.ids.end());
        assert(r.names.size() == 3 && r.names.begin()[0] == "alpha" && r.names.begin()[2] == "charlie");
        assert(r.names.contains("alpha") && !r.names.contains("zzz"));
        assert(r.by_id.size() == 3 && r.by_id.begin()[0].first == 3 && r.by_id.begin()[0].second == "three");
        assert(r.by_id.find(5)->second == "FIVE" && r.by_id.contains(7));
        assert(r.by_name.size() == 3 && r.by_name.begin()[0].first == "alpha" && r.by_name.begin()[0].second == 11);
        assert(r.by_name.find("beta")->second == 22 && !r.by_name.contains("gone"));
    });
}

void erase_at() {
    auto buffer = XBuffer<Keyed>::create(8192);
    auto& map = buffer.plain_root().by_id;
    assert(map.erase_at(map.end()) == map.end());
    map.try_emplace(1, "one");
    const auto [middle, inserted] = map.try_emplace(2, "out-of-line value to retire");
    assert(inserted && middle->first == 2);
    map.try_emplace(3, "three");
    const auto next = map.erase_at(map.find(2));
    assert(next != map.end() && next->first == 3 && map.size() == 2 && !map.contains(2));
    const auto after_last = map.erase_at(map.find(3));
    assert(after_last == map.end());
    const auto loaded = XBuffer<Keyed>::load(buffer.save_verified());
    assert(loaded.plain_root().by_id.size() == 1 && loaded.plain_root().by_id.begin()->second.view() == "one");
    const auto after_only = map.erase_at(map.begin());
    assert(after_only == map.end() && map.empty());
}

// Against std::set and std::map. A key above all others takes the append path (one comparison with the last key); a key
// equal to the last, below all, or in between takes the search.
void insert_in_every_order() {
    XUntypedBuffer buffer(1 << 20);
    auto& root = *buffer.make<Keyed>();
    std::set<int> ids;
    std::map<int, std::string> by_id;
    std::set<std::string> names;
    const auto same = [&] {
        return std::ranges::equal(root.ids, ids) &&
               std::ranges::equal(root.by_id, by_id, [](const auto& a, const auto& b) {
                   return a.first == b.first && a.second == b.second.c_str();
               }) &&
               std::ranges::equal(root.names, names, [](const XString& a, const std::string& b) { return a == b.c_str(); });
    };
    std::uint32_t state = 12345;
    const auto next = [&] {
        state = state * 1103515245u + 12345u;
        return int((state >> 8) % 600u);
    };
    for (int step = 0; step < 900; ++step) {
        const int kind = ids.empty() ? 3 : step % 6;
        const int key = kind == 0 ? *ids.rbegin() + 1 + next() % 3 : kind == 1 ? *ids.rbegin() : kind == 2 ? *ids.begin() - 1 : next();
        const std::string value = "V" + std::to_string(key), name = "k" + std::to_string(key + 100000);
        assert(root.ids.insert(key).second == ids.insert(key).second);
        assert(root.by_id.try_emplace(key, value.c_str()).second == by_id.try_emplace(key, value).second);
        assert(root.names.emplace(name.c_str()).second == names.insert(name).second);
        if (step % 50 == 0) assert(same());
    }
    for (int key : {*ids.rbegin() + 7, *ids.begin()}) {
        root.by_id[key] = "replaced";
        by_id[key] = "replaced";
    }
    assert(same());
}

// Records in records in vectors survive the moves of every vector that grows, and the growth of the buffer.
void nested_records() {
    XUntypedBuffer buffer(4096);
    buffer.make<Town>()->name = "a town with a long name";
    const std::string street = "a street that does not fit the head";
    for (int i = 0; i < 50; ++i) {
        buffer.grow(4096);
        auto& person = buffer.root<Town>().people.emplace_back();
        person.id = i;
        person.numbers = {-i, i / 3.0, i * 0.5f, char('a' + i % 26), i % 2 == 0};
        person.home.city = "home";
        person.home.street = street;
        person.work.city = "work " + std::to_string(i);
        person.ranks["leader"] = i;
        for (int s = 0; s < 5; ++s) {
            auto& skill = person.skills.emplace_back(
#if XBUFFER_SCHEMA_REFLECTION
                buffer.allocator<char>()
#endif
            );
            skill.name = "skill number " + std::to_string(s);
            for (int level = 0; level <= s; ++level) skill.levels.push_back(level + i);
        }
    }
    every_way<Town>(buffer, [&](const Town& town) {
        assert(town.name == "a town with a long name" && town.people.size() == 50);
        for (int i = 0; i < 50; ++i) {
            const auto& person = town.people[i];
            const auto& n = person.numbers;
            assert(person.id == i && n.a == -i && n.b == i / 3.0 && n.c == i * 0.5f && n.d == char('a' + i % 26));
            assert(n.e == (i % 2 == 0) && person.home.city == "home" && person.home.street == street.c_str());
            assert(person.work.city == ("work " + std::to_string(i)).c_str() && person.work.street.empty());
            assert(person.ranks.size() == 1 && person.ranks.find("leader")->second == i && person.skills.size() == 5);
            for (int s = 0; s < 5; ++s) {
                assert(person.skills[s].name == ("skill number " + std::to_string(s)).c_str());
                assert(int(person.skills[s].levels.size()) == s + 1 && person.skills[s].levels.back() == s + i);
            }
        }
    });
}

void iterators() {
    auto buffer = XBuffer<FirstBlocks>::create(4096);
    auto& v = buffer.plain_root().exact;
    assert(v.begin() == v.end());
    for (int i = 0; i < 8; ++i) v.push_back(7 - i);
    int* data = v.data();
    Iterator it = v.begin();
    assert(std::to_address(it) == data && std::to_address(v.end()) == data + 8);
    assert(&*it == data && it[3] == 4 && *(it + 2) == 5 && *(2 + it) == 5);
    assert(v.end() - v.begin() == 8 && (v.end() - 1)[0] == 0);
    ConstIterator constant = it;
    assert(constant == it && constant < v.end() && (v.end() <=> constant) > 0);
    ++it; it++; --it; it += 3; it -= 1;
    assert(it - v.begin() == 3);
    std::sort(v.begin(), v.end());
    assert(std::ranges::is_sorted(v) && std::ranges::find(v, 5) - v.begin() == 5);
    std::span<int> span(v);
    assert(span.data() == data && span.size() == 8);
    // T* converts to an iterator, so positions given as pointers work.
    v.erase(data + 1);
    v.insert(v.data() + 1, 1);
    assert(v.size() == 8 && v[1] == 1 && v[2] == 2);
}

void append_range() {
    auto buffer = XBuffer<Lists>::create(8192);
    auto& scores = buffer.plain_root().scores;
    scores.append_range({});
    assert(scores.empty() && scores.capacity() == 0);
    scores.reserve(3);
    scores.append_range(std::array{10, 20, 30});
    assert(scores.size() == 3 && scores.capacity() == 3);
    scores.append_range(std::span<const std::int32_t>(scores.data() + 1, 2));  // its own elements, while it grows
    const auto capacity = scores.capacity();
    scores.append_range(std::span<const std::int32_t>(scores.data(), 1));
    assert(scores.capacity() == capacity);
    const auto loaded = XBuffer<Lists>::load(buffer.save_verified());
    assert(std::ranges::equal(loaded.plain_root().scores, std::array{10, 20, 30, 20, 30, 10}));
    assert(loaded.plain_root().scores.capacity() == capacity);  // the spare room travels too
}

// In the middle, with room to spare (inline with Clang) and without: values that are elements which move.
void insert_and_erase() {
    auto buffer = XBuffer<Lists>::create(65536);
    auto& v = buffer.plain_root().scores;
    v.reserve(16);
    for (int i = 0; i < 8; ++i) v.push_back(i * 10);
    v.insert(v.begin() + 3, v[5]);
    const auto it = v.insert(v.begin() + 8, -1);
    assert(*it == -1 && v.capacity() == 16);
    assert(std::ranges::equal(v, std::array{0, 10, 20, 50, 30, 40, 50, 60, -1, 70}));
    v.erase(v.begin() + 1);
    v.erase(v.begin() + 4);
    assert(v.capacity() == 16 && std::ranges::equal(v, std::array{0, 20, 50, 30, 50, 60, -1, 70}));
#if XBUFFER_SCRUB_ERASED
    assert(v.data()[8] == 0 && v.data()[9] == 0);  // erase zeroes the slots it leaves
#endif
    while (v.size() < v.capacity()) v.push_back(7);
    v.insert(v.begin() + 1, v[2]);
    assert(v.size() == 17 && v[0] == 0 && v[1] == 50 && v[2] == 20 && v[16] == 7);
    v.assign(9, v[1]);
    assert(v.size() == 9 && std::ranges::count(v, 50) == 9);

    auto& tags = buffer.plain_root().tags;
    tags.push_back("a string with a block of its own");
    const char* block = tags[0].data();
    tags.reserve(64);
    assert(tags[0].data() == block);  // the elements move, their blocks do not
    tags.emplace_back(tags.front());
    tags.insert(tags.begin() + 1, tags.back());
    tags.erase(tags.begin());
    assert(tags.size() == 2 && tags[0] == tags[1] && tags[0] == "a string with a block of its own");
}

// Sizes that no buffer can hold.
void too_large() {
    auto buffer = XUntypedBuffer::create<Lists>(4096);
    auto& root = buffer.root<Lists>();
    constexpr std::size_t huge = sizeof(std::size_t) == 8 ? std::size_t(1ull << 32) : SIZE_MAX;
    assert(throws([&] { root.scores.reserve(1u << 30); }) && throws([&] { root.scores.reserve(huge); }));
    assert(throws([&] { root.scores.resize(huge); }) && throws([&] { root.scores.assign(huge, 42); }));
    assert(throws([&] { root.owner.reserve(UINT32_MAX); }) && throws([&] { root.owner.reserve(huge); }));
    assert(throws([&] { (void)buffer.allocator<std::int64_t>().allocate(SIZE_MAX); }));
    assert(root.scores.capacity() == 0 && root.owner.capacity() == 0);
    assert(!buffer.grow(SIZE_MAX) && buffer.get_size() == 4096);
}

// The first block holds 4 elements and at least 32 bytes; reserve() and the range assignments are exact.
template <class V, class Value>
void first_block(V& v, std::uint32_t expected, Value value) {
    assert(v.capacity() == 0);
    v.push_back(value);
    assert(v.capacity() == expected);
    const auto* block = v.data();
    for (std::uint32_t i = 1; i < expected; ++i) v.push_back(value);
    assert(v.data() == block && v.capacity() == expected && v.size() == expected);
    v.push_back(v[0]);  // a full vector doubles; the value is an element of the old block
    assert(v.capacity() == 2 * expected && v[expected] == v[0]);
}

void first_blocks() {
    static_assert(fixed_detail::first_capacity<std::uint8_t>() == 32 && fixed_detail::first_capacity<float>() == 8 &&
                  fixed_detail::first_capacity<std::uint64_t>() == 4 && fixed_detail::first_capacity<XString>() == 4);
    auto buffer = XBuffer<FirstBlocks>::create(4096);
    auto& root = buffer.plain_root();
    first_block(root.bytes, 32, std::uint8_t(7));
    first_block(root.shorts, 16, std::uint16_t(7));
    first_block(root.floats, 8, 1.5f);
    first_block(root.wides, 4, std::uint64_t(7));
    root.strings.emplace_back();
    assert(root.strings.capacity() == 4);
    root.exact.reserve(3);
    assert(root.exact.capacity() == 3);
    auto other = XBuffer<FirstBlocks>::create(4096);
    other.plain_root().wides.assign_range(std::array<std::uint64_t, 2>{1, 2});
    assert(other.plain_root().wides.capacity() == 2);
}

// A size above its capacity, and an inline length above the limit, in a string of the root, of an element, and of a map.
template <class T, class Value>
void refuses_corrupt(XUntypedBuffer& buffer, Value value) {
    const XString& string = value(buffer.root<T>());
    auto wire = buffer.save_verified<T>();
    XWireHeader header{};
    std::memcpy(&header, wire.data(), sizeof header);
    assert(header.extent_count == 0);  // so the wire is the image, and offsets are the same in both
    (void)XBuffer<T>::load(wire);
    const auto head = std::size_t(reinterpret_cast<const char*>(&string) - buffer.data());
    if (string.is_inline()) {
        wire[head + 11] = char(0x80 | (XString::inline_max + 1));
    } else {
        const std::uint32_t size = string.capacity_ + 1;
        std::memcpy(wire.data() + head + offsetof(XString, size_), &size, sizeof size);
    }
    assert(throws([&] { (void)XBuffer<T>::load(wire); }));
}

void corrupt_heads() {
    for (const char* text : {"inline", "a string with a block of its own"}) {
        auto lists = XUntypedBuffer::create<Lists>(8192);
        lists.root<Lists>().owner = text;
        lists.root<Lists>().tags.resize(3);
        lists.root<Lists>().tags[2] = text;
        refuses_corrupt<Lists>(lists, [](const Lists& r) -> const XString& { return r.owner; });
        refuses_corrupt<Lists>(lists, [](const Lists& r) -> const XString& { return r.tags[2]; });
        auto keyed = XUntypedBuffer::create<Keyed>(8192);
        keyed.root<Keyed>().by_id.emplace(1, "one");
        keyed.root<Keyed>().by_id.emplace(2, text);
        refuses_corrupt<Keyed>(keyed, [](const Keyed& r) -> const XString& { return r.by_id.find(2)->second; });
    }
}

// For a type with a schema name and one without.
template <class T>
void a_buffer_and_its_root() {
    XUntypedBuffer buffer(4096);
    assert(!buffer.has_root<T>() && throws([&] { (void)buffer.root<T>(); }));
    buffer.make<T>();
    assert(buffer.has_root<T>() && throws([&] { buffer.make<T>(); }));
    const auto stats = buffer.stats();
    assert(stats.total_size == 4096 && stats.used_size > 0 && stats.used_size + stats.free_size == stats.total_size);
    assert(buffer.save().size() < 4096);
    buffer.grow(1024);
    assert(buffer.has_root<T>());
    buffer.shrink_to_fit();
    assert(buffer.has_root<T>());
}

// A buffer that cannot grow where it is throws, keeps its content, and goes on after grow().
void grow_and_go_on() {
    for (auto growth : {XGrowPolicy::InPlace, XGrowPolicy::Explicit}) {
        XUntypedBuffer buffer(512);
        buffer.set_growth_policy(growth);
        auto* root = buffer.make<Lists>();
        root->owner = "owner";
        int pushed = 0;
        assert(throws<XBadAlloc>([&] { for (; pushed < 4096; ++pushed) root->scores.push_back(pushed); }));
        assert(pushed > 0 && buffer.grow(4096));
        root = &buffer.root<Lists>();
        assert(root->owner == "owner" && int(root->scores.size()) == pushed);
        for (int i = 0; i < 32; ++i) root->scores.push_back(pushed + i);
        for (int i = 0; i < pushed + 32; ++i) assert(root->scores[i] == i);
    }
}

// A maximum above MAX_PAYLOAD (2 GiB - 8) is refused with a message that names the limit; the limit itself works.
void payload_limit() {
    const std::size_t gib = std::size_t(1) << 30;
    for (std::size_t bytes : {2 * gib, std::numeric_limits<std::size_t>::max(), std::size_t(XBufferCore::MAX_PAYLOAD) + 1}) {
        for (auto growth : {XGrowPolicy::Explicit, XGrowPolicy::Automatic}) {
            bool refused = false;
            try {
                (void)XUntypedBuffer::create<Lists>(4096, XUntypedBuffer::maximum_capacity(bytes).with_growth(growth));
            } catch (const XException& e) {
                refused = e.code() == XErrc::capacity_exceeded && std::string(e.what()).find("2 GiB") != std::string::npos;
            }
            assert(refused);
        }
    }
    // Automatic growth reserves the whole maximum. A 32-bit host may have no 2 GiB of addresses left.
    try {
        auto buffer = XUntypedBuffer::create<Lists>(
            4096, XUntypedBuffer::maximum_capacity(XBufferCore::MAX_PAYLOAD).with_growth(XGrowPolicy::Automatic));
        buffer.root<Lists>().owner.assign(std::string(1u << 20, 'x'));
        assert(buffer.root<Lists>().owner.size() == (1u << 20));
    } catch (const XBadAlloc&) {
        if (sizeof(void*) == 8) throw;
    }
}
}  // namespace

int main() {
    lists();
    sets_and_maps();
    erase_at();
    insert_in_every_order();
    nested_records();
    iterators();
    append_range();
    insert_and_erase();
    too_large();
    first_blocks();
    corrupt_heads();
    a_buffer_and_its_root<Lists>();
    a_buffer_and_its_root<Address>();
    grow_and_go_on();
    payload_limit();
    std::cout << "OK\n";
}
