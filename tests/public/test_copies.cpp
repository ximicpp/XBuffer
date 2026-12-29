// copy() of a record over another one: from every number of elements to every other, with room in the containers and without, from
// another message, from the same one and from a view, and in a transaction that is taken back. A record whose containers have no
// others in them can keep its blocks, and a nested one gets new ones.
#include "verify.hpp"

#include <xbuffer/ext/transact.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace game {

template <class In>
struct Price {   // large enough that these values of a map stay where they are when other keys come
    std::array<std::int64_t, 8> days;
};
template <class In>
struct Stock {
    std::uint32_t id;
    typename In::String name;
    typename In::template Map<std::int32_t, std::int64_t> counts;
    typename In::template Map<std::uint32_t, Price<In>> prices;
    typename In::template Vector<std::uint16_t> marks;
    typename In::template Optional<typename In::String> title;
};
template <class In>
struct Wide {   // more than what copy() keeps on the stack
    std::array<typename In::String, 32> names;
    typename In::template Vector<Stock<In>> stocks;
};
template <class In>
struct Store {
    Stock<In> first;
    Stock<In> second;
    typename In::template Vector<Stock<In>> stocks;
    typename In::template Map<typename In::String, Stock<In>> shelves;
    typename In::template Vector<Wide<In>> wide;
};

GAME_FIELDS(Price, a)
GAME_FIELDS(Stock, a, b, c, d, e, f)
GAME_FIELDS(Wide, a, b)
GAME_FIELDS(Store, a, b, c, d, e)

template <class In>
checker::Message describe(const Store<In>*) {
    std::string text = "test.Store {first STOCK, second STOCK, stocks [STOCK], shelves <string STOCK>, wide [WIDE]}";
    for (const auto& [name, type] : {std::pair{"WIDE", "{names 32*string, stocks [STOCK]}"},
                                     std::pair{"STOCK", "{id u32, name string, counts <i32 i64>, prices <u32 {days 8*i64}>, marks [u16], title ?string}"}}) {
        for (std::size_t at; (at = text.find(name)) != std::string::npos;) {
            text.replace(at, std::string(name).size(), type);
        }
    }
    return checker::parse(text);
}

}  // namespace game

GAME_RECORD(game::Price, days)
GAME_RECORD(game::Stock, id, name, counts, prices, marks, title)
GAME_RECORD(game::Wide, names, stocks)
GAME_RECORD(game::Store, first, second, stocks, shelves, wide)
XBUFFER_MESSAGE(game::Store<game::Lib>, "test.Store")
XBUFFER_CLIENT_MESSAGE(game::Store<game::Marked>, "test.Store")

namespace {

using Model = game::Store<game::Std>;
using test::LARGE_LIMIT, test::Trusted;

constexpr std::int64_t COUNT = 0x5EC0'0000'0000'0000;   // no other bytes look like this
constexpr std::uint32_t SIZES[] = {0, 1, 4, 20};

// Other content for every `seed`.
template <class In, class Record>
void fill_stock(In&& in, Record& stock, std::uint32_t count, std::uint32_t seed) {
    stock.id = 1000 * seed + count;
    in[stock.name] = std::string(2 * count, static_cast<char>('a' + seed));
    in[stock.counts].clear();
    in[stock.prices].clear();
    for (std::uint32_t i = 0; i != count; ++i) {
        const std::uint32_t key = (i * 7 + seed) % 40;   // in no order
        in[stock.counts][static_cast<std::int32_t>(key)] = COUNT + 100 * seed + i;
        in[stock.prices][key].days[i % 8] = COUNT + 100 * seed + 50 + i;
    }
    in[stock.prices].erase(seed);   // there is a free place in the block then
    in[stock.marks].clear();
    for (std::uint32_t i = 0; i != count; ++i) {
        in[stock.marks].push_back(static_cast<std::uint16_t>(seed + i));
    }
    if (count % 2 == 0) {
        in[stock.title].reset();
    } else {
        in[stock.title] = std::string(count, static_cast<char>('A' + seed));
    }
}
template <class In, class Record>
void fill_wide(In&& in, Record& wide, std::uint32_t count, std::uint32_t seed) {
    for (std::uint32_t i = 0; i != count; ++i) {
        in[wide.names[i + 5]] = std::string(i + seed, 'w');
    }
    in[wide.stocks].resize(count);
    for (std::uint32_t i = 0; i != count; ++i) {
        fill_stock(in, in[wide.stocks][i], count - i, seed + i);
    }
}
template <class In, class Root>
void fill(In&& in, Root& root, std::uint32_t count, std::uint32_t seed) {
    fill_stock(in, root.first, count, seed);
    fill_stock(in, root.second, count / 2, seed + 1);
    in[root.stocks].resize(3);
    fill_stock(in, in[root.stocks][1], count, seed + 2);
    fill_stock(in, in[root.shelves]["a shelf with a name"], count, seed + 3);
    in[root.wide].resize(2);
    fill_wide(in, in[root.wide][0], count, seed + 4);
    fill_wide(in, in[root.wide][1], count / 2, seed);
}

template <class Message>
struct Pair {
    lib::XBuffer<Message> buffer{LARGE_LIMIT};
    Model model{};

    Pair(std::uint32_t count, std::uint32_t seed, bool loaded) {
        fill(buffer, *buffer, count, seed);
        fill(game::Direct{}, model, count, seed);
        if (loaded) {   // then no container has room
            const std::string message = test::packed(buffer);
            EXPECT(Trusted(LARGE_LIMIT).load(buffer, message));
        }
    }
};

std::set<std::uint64_t> counts_in(std::string_view bytes) {
    std::set<std::uint64_t> found;
    for (std::size_t at = 0; at + 8 <= bytes.size(); at += 4) {
        std::uint64_t number;
        std::memcpy(&number, bytes.data() + at, 8);
        if (number >> 48 == COUNT >> 48) {
            found.insert(number);
        }
    }
    return found;
}
// Nor does a message for players hold a count that was there before.
template <class Message>
void verify(Pair<Message>& pair) {
    test::verify(pair.buffer, pair.model);
    if (test::IS_MARKED<Message>) {
        EXPECT(counts_in(test::borrowed(pair.buffer)) == counts_in(test::packed(pair.buffer)));
    }
}

// One of these copies. `other` is a message, a view or the model of `to` itself.
constexpr int COPIES = 7;
template <class To, class Root, class From, class Other>
void copy_one(int which, To&& to, Root& root, const From& from, const Other& other) {
    switch (which) {
        case 0:
            return to.copy(root.first, from, from[other.stocks][1]);
        case 1:
            return to.copy(to[root.stocks][1], from, other.second);
        case 2:
            return to.copy(to[root.stocks][0], from, from[other.shelves].find("a shelf with a name")->second);
        case 3:
            return to.copy(to[root.shelves]["a shelf with a name"], from, other.first);
        case 4:
            return to.copy(to[root.wide][0], from, from[other.wide][1]);
        case 5:
            return to.copy(to[to[root.wide][0].stocks].emplace_back(), from, other.second);
        default:
            return to.copy(root.second.counts, from, other.first.counts);
    }
}

template <class Message>
void between_messages(std::uint32_t before, std::uint32_t after, bool to_loaded, bool from_loaded, bool room) {
    const auto pair = [&] {
        Pair<Message> to(before, 1, to_loaded);
        if (room) {
            EXPECT(to.buffer.reserve(200000));   // so that the copy can go to the end at once
        }
        return to;
    };
    const game::Direct direct;
    const Pair<Message> from(after, 5, from_loaded);
    const test::Aligned aligned(test::packed(from.buffer));
    const auto view = Trusted(LARGE_LIMIT).template view<Message>(aligned.bytes());
    REQUIRE(view);
    Pair<Message> all = pair();
    for (int which = 0; which != COPIES; ++which) {
        Pair<Message> to = pair();
        copy_one(which, to.buffer, *to.buffer, from.buffer, *from.buffer);
        copy_one(which, direct, to.model, direct, from.model);
        verify(to);
        to.buffer[to.buffer->first.prices][77].days[0] = 1;   // the maps take new keys after a copy
        to.buffer[to.buffer->second.counts][77] = 1;
        to.model.first.prices[77].days[0] = to.model.second.counts[77] = 1;
        verify(to);
        copy_one(which, to.buffer, *to.buffer, view, *view);   // over what the first one made
        copy_one(which, direct, to.model, direct, from.model);
        verify(to);
        copy_one(which, to.buffer, *to.buffer, to.buffer, *to.buffer);   // within one message
        copy_one(which, direct, to.model, direct, to.model);
        verify(to);
        copy_one(which, all.buffer, *all.buffer, from.buffer, *from.buffer);
        copy_one(which, direct, all.model, direct, from.model);
    }
    verify(all);
    for (const bool keep : {false, true}) {
        Pair<Message> to = pair();
        const auto done = transact(to.buffer, [&](const Message& store, lib::XWriter& writer) {
            writer.copy(store.first, from.buffer, from.buffer->second);
            writer.copy(store.second, from.buffer, from.buffer->first);
            writer.copy(to.buffer[store.wide][0], from.buffer, from.buffer[from.buffer->wide][1]);
            return keep;
        });
        EXPECT(done.code() == (keep ? lib::XErrc::ok : lib::XErrc::refused));
        if (keep) {
            to.model.first = from.model.second;
            to.model.second = from.model.first;
            to.model.wide[0] = from.model.wide[1];
        }
        verify(to);
    }
    test::verify_packed(from.buffer, test::content_of(from.model));
}

template <class Message>
void all_sizes(const char* name) {
    for (const std::uint32_t before : SIZES) {
        for (const std::uint32_t after : SIZES) {
            for (int state = 0; state != 8; ++state) {
                test::gWhere = std::string(name) + ": " + std::to_string(before) + " -> " + std::to_string(after) + ", state " +
                               std::to_string(state);
                between_messages<Message>(before, after, (state & 1) != 0, (state & 2) != 0, (state & 4) != 0);
            }
        }
    }
    test::gWhere.clear();
}

}  // namespace

int main() {
    all_sizes<game::Store<game::Lib>>("own programs");
    all_sizes<game::Store<game::Marked>>("players");
    return test::finish("test_copies");
}
