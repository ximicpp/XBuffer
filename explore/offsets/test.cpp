// Tests of the prototype: random changes against the containers of the standard library, damaged messages, and the mistakes
// that this way of writing makes possible.
//
//     g++ -std=c++20 -O2 -Wall -Wextra test.cpp -o test && ./test [seed]
#include "message.hpp"

#include <array>
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

using std::uint32_t, std::uint64_t, std::int32_t;

namespace game {
struct Item {
    uint32_t id;
    int32_t count;
    off::Text name;
    off::List<uint32_t> gems;
};
struct Large {
    std::array<uint64_t, 5> values;
};
enum class Kind : std::uint8_t { none, sword, shield, bow };
struct Hero {
    uint64_t id;
    off::Text name;
    uint32_t level;
    bool alive;
    Kind kind;
    std::uint16_t spare;
    std::array<off::Text, 2> titles;
    off::List<uint32_t> numbers;
    off::List<Item> items;
    off::Map<uint32_t, Item> bag;
    off::Map<off::Text, int32_t> scores;
    off::Map<uint64_t, Large> large;
    off::Map<std::int16_t, std::int16_t> small;
    off::Map<off::Text, Item> named;
    off::List<off::List<uint32_t>> nested;
};
}  // namespace game
OFF_RECORD(game::Item, id, count, name, gems)
OFF_RECORD(game::Large, values)
OFF_RECORD(game::Hero, id, name, level, alive, kind, spare, titles, numbers, items, bag, scores, large, small, named, nested)

namespace {

using game::Hero;
using Message = off::Message<Hero>;
using off::From;
using off::Result;

struct Item {   // the same data in the standard library
    uint32_t id = 0;
    int32_t count = 0;
    std::string name;
    std::vector<uint32_t> gems;
};
struct Model {
    uint64_t id = 0;
    std::string name;
    uint32_t level = 0;
    bool alive = false;
    game::Kind kind{};
    std::array<std::string, 2> titles;
    std::vector<uint32_t> numbers;
    std::vector<Item> items;
    std::map<uint32_t, Item> bag;
    std::map<std::string, int32_t> scores;
    std::map<uint64_t, std::array<uint64_t, 5>> large;
    std::map<std::int16_t, std::int16_t> small;
    std::map<std::string, Item> named;
    std::vector<std::vector<uint32_t>> nested;
};

#define CHECK(x) ((x) ? void() : failed(#x, __LINE__))
[[noreturn]] void failed(const char* what, int line) {
    std::fprintf(stderr, "test.cpp:%d: %s\n", line, what);
    std::exit(1);
}

// ---------------------------------------------------------------- the same content?

template <class R>
bool same(const R&, uint32_t a, uint32_t b) { return a == b; }
template <class R>
bool same(const R&, int32_t a, int32_t b) { return a == b; }
template <class R>
bool same(const R&, std::int16_t a, std::int16_t b) { return a == b; }
template <class R>
bool same(const R&, std::string_view a, const std::string& b) { return a == b; }
template <class R>
bool same(const R& m, const off::Text& a, const std::string& b) { return m[a] == b; }
template <class R>
bool same(const R&, const game::Large& a, const std::array<uint64_t, 5>& b) { return a.values == b; }
template <class R, class T, class U>
bool same(const R& m, const off::List<T>& a, const std::vector<U>& b) {
    const auto all = m[a];
    bool fine = all.size() == b.size();
    for (std::size_t i = 0; fine && i != b.size(); ++i) {
        fine = same(m, all[i], b[i]);
    }
    return fine;
}
template <class R>
bool same(const R& m, const game::Item& a, const Item& b) {
    return a.id == b.id && a.count == b.count && same(m, a.name, b.name) && same(m, a.gems, b.gems);
}
template <class R, class K, class V, class L, class W>
bool same(const R& m, const off::Map<K, V>& a, const std::map<L, W>& b) {
    const auto all = m[a];
    if (all.size() != b.size()) {
        return false;
    }
    auto wanted = b.begin();
    for (const auto [key, value] : all) {
        if (key != wanted->first || !same(m, value, wanted->second) || all.find(wanted->first) != &value) {
            return false;
        }
        ++wanted;
    }
    return true;
}
template <class R>
bool same_hero(const R& m, const Model& b) {
    const Hero& a = m.root();
    return a.id == b.id && same(m, a.name, b.name) && a.level == b.level && a.alive == b.alive && a.kind == b.kind &&
           same(m, a.titles[0], b.titles[0]) && same(m, a.titles[1], b.titles[1]) && same(m, a.numbers, b.numbers) &&
           same(m, a.items, b.items) && same(m, a.bag, b.bag) && same(m, a.scores, b.scores) && same(m, a.large, b.large) &&
           same(m, a.small, b.small) && same(m, a.named, b.named) && same(m, a.nested, b.nested);
}

// ---------------------------------------------------------------- random changes

class Player {
public:
    explicit Player(uint64_t seed) : mRandom(seed) {}

    uint32_t below(uint32_t n) { return static_cast<uint32_t>(mRandom() % n); }
    std::string text() {
        static constexpr uint32_t LENGTHS[] = {0, 3, 7, 8, 9, 15, 16, 17, 31, 33, 90, 600};
        std::string s(below(4) == 0 ? LENGTHS[below(12)] : below(24), ' ');
        for (char& c : s) {
            c = below(16) == 0 ? static_cast<char>(below(256)) : static_cast<char>('a' + below(3));
        }
        return s;
    }
    std::string key() {   // many start alike, some hold zeros
        static const char* const STARTS[] = {"", "player_", "player_number_"};
        std::string s = STARTS[below(3)] + std::to_string(below(40));
        if (below(8) == 0) {
            s += std::string(1 + below(2), '\0');
        }
        return s;
    }
    void item(Message& m, game::Item& a, Item& b) {
        a.id = b.id = below(1000);
        a.count = b.count = static_cast<int32_t>(below(100)) - 50;
        b.name = text();
        m[a.name] = b.name;
        b.gems.assign(below(6), below(9));
        m[a.gems].assign(b.gems);
    }
    template <class T>
    T& any(std::vector<T>& v) { return v[below(static_cast<uint32_t>(v.size()))]; }

    void change(Message& m, Model& model) {
        Hero& a = m.root();
        Model& b = model;
        switch (below(31)) {
        case 0: a.id = b.id = mRandom(); break;
        case 1: a.level = ++b.level; break;
        case 2: a.alive = b.alive = !b.alive; a.kind = b.kind = game::Kind(below(4)); break;
        case 3: b.name = text(); m[a.name] = b.name; break;
        case 4: { const std::string s = text(); b.name += s; m[a.name].append(s); break; }
        case 5: { const uint32_t i = below(2); b.titles[i] = text(); m[a.titles[i]] = b.titles[i]; break; }
        case 6: b.numbers.push_back(below(99)); m[a.numbers].push_back(b.numbers.back()); break;
        case 7: if (!b.numbers.empty()) { b.numbers.pop_back(); m[a.numbers].pop_back(); } break;
        case 8: { const uint32_t n = below(200); b.numbers.resize(n); m[a.numbers].resize(n); break; }
        case 9: { const std::vector<uint32_t> v(below(50), 7); b.numbers.insert(b.numbers.end(), v.begin(), v.end());
                  m[a.numbers].append(v); break; }
        case 10: { const uint32_t i = below(static_cast<uint32_t>(b.numbers.size()) + 1), x = below(99);
                   b.numbers.insert(b.numbers.begin() + i, x); m[a.numbers].insert(m[a.numbers].begin() + i, std::move(uint32_t{x}));
                   break; }
        case 11: { std::erase_if(b.numbers, [](uint32_t x) { return x % 3 == 0; });
                   m[a.numbers].erase_if([](uint32_t x) { return x % 3 == 0; }); break; }
        case 12: case 13: item(m, m[a.items].emplace_back(), b.items.emplace_back()); break;
        case 14: if (!b.items.empty()) { const uint32_t i = below(static_cast<uint32_t>(b.items.size()));
                     b.items.erase(b.items.begin() + i); m[a.items].erase(m[a.items].begin() + i); } break;
        case 15: { const auto less = [](const auto& x, const auto& y) { return x.id < y.id; };   // with the content of the records
                   std::stable_sort(b.items.begin(), b.items.end(), less);
                   std::stable_sort(m[a.items].begin(), m[a.items].end(), less); break; }
        case 16: { std::erase_if(b.items, [](const Item& x) { return x.count > 0; });
                   m[a.items].erase_if([](const game::Item& x) { return x.count > 0; }); break; }
        case 17: if (!b.items.empty()) {   // from a list into a map, with its content
                     const uint32_t i = below(static_cast<uint32_t>(b.items.size())), k = below(50);
                     b.bag[k] = b.items[i]; b.items.erase(b.items.begin() + i);
                     game::Item taken = m[a.items].extract(m[a.items].begin() + i);
                     game::Item& place = m[a.bag][k];
                     place = std::move(taken);         // what was there is in `taken` now
                     off::Walk::give(m, taken);
                 } break;
        case 18: case 19: { const uint32_t k = below(50); item(m, m[a.bag][k], b.bag[k]); break; }
        case 20: case 21: { const uint32_t k = below(50); CHECK(m[a.bag].erase(k) == (b.bag.erase(k) == 1)); break; }
        case 22: { const std::string k = key(); b.scores[k] += 3; m[a.scores][k] += 3; break; }
        case 23: { const std::string k = key(); CHECK(m[a.scores].erase(k) == (b.scores.erase(k) == 1)); break; }
        case 24: { const uint64_t k = below(30) * uint64_t{1} << 33; b.large[k][below(5)] = 5; m[a.large][k].values = b.large[k]; break; }
        case 25: { const uint64_t k = below(30) * uint64_t{1} << 33; CHECK(m[a.large].erase(k) == (b.large.erase(k) == 1)); break; }
        case 26: { const auto k = static_cast<std::int16_t>(below(60) - 30); b.small[k] = k; m[a.small][k] = k; break; }
        case 27: { const std::string k = key(); item(m, m[a.named][k], b.named[k]); break; }
        case 28: { const std::string k = key(); CHECK(m[a.named].erase(k) == (b.named.erase(k) == 1)); break; }
        case 29: { const std::vector<uint32_t> v(below(9), 1); b.nested.push_back(v); m[m[a.nested].emplace_back()].assign(v); break; }
        case 30: switch (below(12)) {
                 case 0: b.items.clear(); m[a.items].clear(); break;
                 case 1: b.bag.clear(); m[a.bag].clear(); break;
                 case 2: b.scores.clear(); m[a.scores].clear(); break;
                 case 3: b.nested.clear(); m[a.nested].clear(); break;
                 case 4: b.large.clear(); m[a.large].clear(); break;
                 case 5: b.numbers.clear(); m[a.numbers].clear(); break;
                 default: break;
                 }
        }
    }

private:
    std::mt19937_64 mRandom;
};

// A copy at the end of a block of memory, where a read behind it is found.
struct Exact {
    explicit Exact(std::string_view s) : bytes(new uint64_t[s.size() / 8]), size(s.size()) { std::memcpy(bytes.get(), s.data(), size); }
    std::string_view view() const { return {reinterpret_cast<const char*>(bytes.get()), size}; }
    std::unique_ptr<uint64_t[]> bytes;
    std::size_t size;
};

void random_changes(uint64_t seed, int rounds) {
    Player player(seed);
    Message m, other;
    Model model;
    std::string packed, again;
    for (int round = 0; round != rounds; ++round) {
        for (uint32_t n = player.below(60); n != 0; --n) {
            player.change(m, model);
        }
        CHECK(same_hero(std::as_const(m), model) && m.dead_bytes() < m.size_bytes());
        switch (player.below(6)) {
        case 0: {   // the memory itself, copied into an object
            CHECK(other.load<From::our_servers>(m.bytes()) == Result::ok);
            CHECK(same_hero(std::as_const(other), model));
            std::swap(m, other);
            break;
        }
        case 1: {   // received in place
            const std::string_view message = m.bytes();
            std::memcpy(other.prepare(message.size()).data(), message.data(), message.size());
            CHECK(other.commit<From::our_servers>(message.size()) == Result::ok);
            std::swap(m, other);
            break;
        }
        case 2: {   // packed: checked, seen in place, and always the same bytes for the same content
            CHECK(m.pack(packed));
            const Exact exact(packed);
            const auto view = off::View<Hero>::open<From::anyone>(exact.view());
            CHECK(view && same_hero(view, model));
            CHECK(other.load<From::anyone>(packed) == Result::ok);
            CHECK(same_hero(std::as_const(other), model));
            CHECK(other.pack(again) && again == packed);
            std::swap(m, other);
            break;
        }
        case 3: {   // the memory, seen in place
            const Exact exact(m.bytes());
            CHECK(same_hero(off::View<Hero>::open<From::our_servers>(exact.view()), model));
            break;
        }
        case 4: {   // copied record by record into another message
            other.clear();
            other.copy(other.root(), m, m.root());
            CHECK(same_hero(std::as_const(other), model));
            CHECK(m.pack(packed) && other.pack(again) && again == packed);
            break;
        }
        default: break;   // goes on in the same pieces of memory
        }
        if (player.below(150) == 0) {
            m.clear();
            model = {};
        }
    }
}

// ---------------------------------------------------------------- damaged messages

template <class R>
uint64_t read_everything(const R& m) {   // of a view: every access may find nonsense, none may leave the message
    const Hero& a = m.root();
    uint64_t sum = a.level;
    const auto text = [&](std::string_view s) {
        for (const char c : s) {
            sum += static_cast<unsigned char>(c);
        }
    };
    const auto numbers = [&](const off::List<uint32_t>& list) {
        for (const uint32_t x : m[list]) {
            sum += x;
        }
    };
    const auto item = [&](const game::Item& x) {
        text(m[x.name]);
        numbers(x.gems);
    };
    text(m[a.name]);
    text(m[a.titles[0]]);
    numbers(a.numbers);
    for (const auto& x : m[a.items]) item(x);
    for (const auto [k, x] : m[a.bag]) item(x);
    for (const auto [k, x] : m[a.scores]) { text(k); sum += static_cast<uint64_t>(x); }
    for (const auto [k, x] : m[a.large]) sum += k + x.values[4];
    for (const auto [k, x] : m[a.named]) { text(k); item(x); }
    for (const auto& x : m[a.nested]) numbers(x);
    sum += m[a.scores].contains("player_7") + m[a.named].contains("player_number_3") + m[a.bag].contains(7);
    return sum;
}

void damaged_messages(uint64_t seed, int count) {
    Player player(seed);
    Message m, target;
    Model model;
    for (int i = 0; i != 60; ++i) {
        player.change(m, model);
    }
    std::string good;
    CHECK(m.pack(good));
    uint64_t refused = 0, accepted = 0, sum = 0;
    std::string again;
    const auto try_one = [&](const Exact& message) {
        if (target.load<From::anyone>(message.view()) == Result::ok) {
            ++accepted;   // another number or character: then it is a message like any other, and packs to the same bytes
            sum += read_everything(std::as_const(target));
            CHECK(target.pack(again) && again == message.view());
        } else {
            ++refused;
        }
        if (const auto view = off::View<Hero>::open<From::anyone>(message.view())) {
            sum += read_everything(view);
        }
    };
    for (std::size_t at = 0; at != good.size(); ++at) {   // every bit alone
        for (int bit = 0; bit != 8; ++bit) {
            Exact x(good);
            reinterpret_cast<unsigned char*>(x.bytes.get())[at] ^= static_cast<unsigned char>(1u << bit);
            try_one(x);
        }
    }
    for (int i = 0; i != count; ++i) {   // words that look like handles, and shorter messages
        Exact x(std::string_view(good).substr(0, player.below(4) == 0 ? player.below(static_cast<uint32_t>(good.size() / 8)) * 8 : good.size()));
        if (x.size < sizeof(off::Header) + 8) {
            try_one(x);
            continue;
        }
        auto* const words = reinterpret_cast<uint32_t*>(x.bytes.get());
        const auto n = static_cast<uint32_t>(x.size / 4);
        words[2] = static_cast<uint32_t>(x.size);   // used
        for (uint32_t k = 1 + player.below(3); k != 0; --k) {
            words[8 + player.below(n - 8)] = player.below(3) == 0 ? ~player.below(64) : player.below(n) * 4 + player.below(2) * player.below(4);
        }
        try_one(x);
    }
    std::printf("damaged: %llu refused, %llu still a message, %u\n", static_cast<unsigned long long>(refused),
                static_cast<unsigned long long>(accepted), static_cast<unsigned>(sum % 10));
}

// One rule of the check at a time: a message that breaks only this one is refused.
void broken_rules() {
    Message m, target;
    m->alive = true;
    m[m->name] = "abc";
    m[m->titles[0]] = "a text of 25 characters..";
    m[m->numbers].assign(std::array<uint32_t, 3>{1, 2, 3});
    for (const uint32_t k : {5u, 6u, 7u}) {
        m[m->bag][k].count = 1;
        m[m->scores]["key_" + std::to_string(k)] = 1;
        m[m->small][static_cast<std::int16_t>(k)] = 1;
    }
    std::string good;
    CHECK(m.pack(good) && target.load<From::anyone>(good) == Result::ok);
    const auto refused = [&](auto change) {
        std::string bad = good;
        Hero& hero = *reinterpret_cast<Hero*>(bad.data() + sizeof(off::Header));
        change(bad, hero);
        off::store<uint32_t>(bad.data() + 4, static_cast<uint32_t>(bad.size()));   // Header::used
        const bool before = target->alive;
        CHECK(off::load<off::Header>(bad.data()).used == bad.size());
        return target.load<From::anyone>(bad) == Result::damaged && target->alive == before;
    };
    using Bytes = std::string;
    const auto at = [](Bytes& b, const off::Handle& h) { return b.data() + h.block(); };
    CHECK(!refused([](Bytes&, Hero& h) { h.id = 7; }) && target->id == 7);
    CHECK(refused([](Bytes&, Hero& h) { off::store<char>(&h.alive, 2); }));
    CHECK(refused([](Bytes&, Hero& h) { h.name.size = 'x'; }));                               // behind the text in a handle
    CHECK(refused([](Bytes&, Hero& h) { h.name.at = 2; }));                                   // no characters, but marked
    CHECK(refused([](Bytes&, Hero& h) { h.name.at = 2 | 8 << 2; }));                          // 8 characters in a handle
    CHECK(refused([](Bytes&, Hero& h) { h.titles[0].size = 7; }));                            // short enough for the handle
    CHECK(refused([](Bytes&, Hero& h) { h.titles[0].size = 33; }));                           // longer than its block
    CHECK(refused([](Bytes&, Hero& h) { h.titles[1].at = h.titles[0].at; h.titles[1].size = 25; }));   // one block twice
    CHECK(refused([&](Bytes& b, Hero& h) { at(b, h.titles[0])[25] = 1; }));                   // behind the text in its block
    CHECK(refused([&](Bytes& b, Hero& h) { at(b, h.numbers)[12] = 1; }));                     // behind the elements
    CHECK(refused([](Bytes&, Hero& h) { h.numbers.at |= 1; }));                               // a block with room
    CHECK(refused([](Bytes&, Hero& h) { h.items.at = 64; }));                                 // empty, but it has a place
    CHECK(refused([](Bytes&, Hero& h) { h.items.size = 1; }));
    CHECK(refused([&](Bytes& b, Hero& h) { off::store<uint32_t>(at(b, h.bag), 6); }));        // equal keys
    CHECK(refused([&](Bytes& b, Hero& h) { off::store<uint32_t>(at(b, h.bag), 9); }));        // keys in another order
    CHECK(refused([&](Bytes& b, Hero& h) { at(b, h.scores)[8 + 5] = '5'; }));                 // equal texts as keys
    CHECK(refused([&](Bytes& b, Hero& h) { at(b, h.scores)[8 + 5] = '1'; }));
    CHECK(refused([&](Bytes& b, Hero& h) { at(b, h.small)[6] = 1; }));                        // behind the keys
    CHECK(refused([](Bytes& b, Hero&) { b.append(8, '\0'); }));                               // something behind the end
    CHECK(refused([](Bytes& b, Hero&) { b.resize(b.size() - 8); }));
    CHECK(refused([](Bytes& b, Hero&) { b[20] = 1; }));                                       // Header::extra
}

// ---------------------------------------------------------------- mistakes

// The program ends with a message.
template <class F>
bool ends(const char* what, F f) {
    int to[2];
    CHECK(pipe(to) == 0);
    std::fflush(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        dup2(to[1], 2);
        close(to[0]);
        f();
        _exit(0);
    }
    close(to[1]);
    std::string said;
    char part[4096];
    for (ssize_t n; (n = read(to[0], part, sizeof(part))) > 0;) {
        said.append(part, static_cast<std::size_t>(n));
    }
    close(to[0]);
    int status = 0;
    waitpid(child, &status, 0);
    return !(WIFEXITED(status) && WEXITSTATUS(status) == 0) && said.find(what) != std::string::npos;
}

void mistakes() {
    // A container of a larger message, asked for in a small one: found in every build.
    CHECK(ends("another message", [] {
        Message large, small;
        large[large->numbers].resize(10000);
        large[large->items].emplace_back();
        std::printf("%zu", small[large[large->items][0].name].size());
        small[large->items].emplace_back();
    }));
    if constexpr (OFF_DEBUG) {   // of any other message: found in a debug build
        CHECK(ends("another message", [] {
            Message a, b;
            a[a->numbers].resize(40);
            b[b->name] = "a name in a block of its own";
            std::printf("%u", b[a->numbers][0]);
        }));
        CHECK(ends("another message", [] {   // the list has moved, and with it the record
            Message m;
            game::Item& first = m[m->items].emplace_back();
            m[first.name] = "a name in a block of its own";
            const off::Text& name = first.name;
            for (int i = 0; i != 100; ++i) {
                m[m->items].emplace_back();
            }
            m[m->items].clear();
            off::Text old;
            std::memcpy(static_cast<void*>(&old), &name, sizeof(old));
            std::printf("%zu", m[old].size());
            old.at = 0;
        }) || OFF_ASAN);
    }
#if OFF_ASAN
    CHECK(ends("AddressSanitizer", [] {   // a reference that ended with bytes()
        Message m;
        game::Item& item = m[m->bag][7];
        static_cast<void>(m.bytes());
        item.count = 1;
    }));
#endif
}

// ---------------------------------------------------------------- single cases

void single_cases() {
    {   // references stay while the memory grows
        Message m;
        game::Item& item = m[m->bag][7];
        m[item.name] = "Sword";
        for (uint32_t i = 0; i != 100000; ++i) {
            m[m->numbers].push_back(i);
        }
        item.count = 3;
        CHECK(m[m->bag].find(7) == &item && m[m->numbers][99999] == 99999);
        Message copy;
        CHECK(copy.load<From::our_servers>(m.bytes()) == Result::ok);
        CHECK(copy[copy->bag].find(7)->count == 3 && copy[copy->numbers].size() == 100000);
    }
    {   // the values of a map stay when other keys come and go, as long as it has room
        Message m;
        m[m->bag].reserve(64);
        game::Item& item = m[m->bag][30];
        for (uint32_t i = 0; i != 60; ++i) {
            m[m->bag][i].id = i;
        }
        for (uint32_t i = 0; i != 30; ++i) {
            m[m->bag].erase(i);
        }
        CHECK(m[m->bag].find(30) == &item && item.id == 30);
    }
    {   // limits and other types
        Message m(4096);
        m[m->numbers].resize(4096);
        CHECK(m.bytes().empty());
        std::string out;
        CHECK(!m.pack(out));
        Message large;
        large[large->numbers].resize(4096);
        CHECK(m.load<From::our_servers>(large.bytes()) == Result::too_large);
        CHECK(m.load<From::our_servers>("short") == Result::not_a_message);
        std::string wrong(large.bytes());
        wrong[16] ^= 1;
        CHECK(m.load<From::our_servers>(wrong) != Result::ok);
    }
    {   // dead blocks do not pile up: 100,000 exchanges in a message of 100 items
        Message m;
        for (uint32_t i = 0; i != 100000; ++i) {
            m[m[m->bag][i % 200].name] = std::string(8 + i % 40, 'x');
            m[m->bag].erase((i + 100) % 200);
            if (i % 100 == 0) {
                static_cast<void>(m.bytes());
            }
        }
        CHECK(m.bytes().size() < 40000);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const uint64_t seed = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 1;
    const int rounds = argc > 2 ? std::atoi(argv[2]) : 3000;
    single_cases();
    broken_rules();
    mistakes();
    random_changes(seed, rounds);
    damaged_messages(seed, 30 * rounds);
    std::printf("all fine (debug checks %s, address sanitizer %s)\n", OFF_DEBUG ? "on" : "off", OFF_ASAN ? "on" : "off");
}
