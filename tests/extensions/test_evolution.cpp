// Type evolution: programs with different versions of one message exchange it, in every direction and form, also as deltas. The checker of
// tests/format, which has the versions as text, says what each of them has to find in a message of any other. Two versions of
// the third step that do not follow each other are in test_handshake.
//
//   test_evolution [SEED [MESSAGES]]
#include "../format/random_messages.hpp"
#include "support.hpp"
#include "verify.hpp"

#include <xbuffer/ext/evolution.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <tuple>

using lib::XMap, lib::XOptional, lib::XSpare, lib::XString, lib::XVector;

namespace city {

enum class Mood : std::uint8_t { calm, angry };
struct Reward {
    std::uint32_t item;
    std::uint32_t count;
};

struct Stats1 {
    std::int32_t attack;
    XSpare<12> rest;
};
struct Stats2 {
    std::int32_t attack;
    std::int16_t defense;
    bool ready;
    XSpare<9> rest;
};
struct Stats3 {
    std::int32_t attack;
    std::int16_t defense;
    bool ready;
    Mood mood;
    XOptional<std::uint32_t> bonus;
};

// The records inside change along with the city, in every place where a record can stand.
struct City1 {
    std::uint64_t id;
    XString name;
    Stats1 stats;
    XVector<Stats1> squads;
    XMap<std::uint32_t, Stats1> heroes;
    std::array<Stats1, 2> gates;
    XOptional<Stats1> guest;
    XSpare<24> rest;
};
struct City2 {
    std::uint64_t id;
    XString name;
    Stats2 stats;
    XVector<Stats2> squads;
    XMap<std::uint32_t, Stats2> heroes;
    std::array<Stats2, 2> gates;
    XOptional<Stats2> guest;
    std::uint32_t walls;
    bool open;
    XSpare<19> rest;
};
struct City3 {
    std::uint64_t id;
    XString name;
    Stats3 stats;
    XVector<Stats3> squads;
    XMap<std::uint32_t, Stats3> heroes;
    std::array<Stats3, 2> gates;
    XOptional<Stats3> guest;
    std::uint32_t walls;
    bool open;
    XSpare<3> gap;
    std::uint64_t founded;
    Reward reward;
};

// Exchanged with players.
struct Score1 {
    XVector<std::uint32_t> points;
    XSpare<8> rest;
};
struct Score2 {
    XVector<std::uint32_t> points;
    std::uint32_t round;
    XSpare<4> rest;
};

// What the checker knows of them.
const std::string STATS1 = "{attack i32, rest spare12}";
const std::string STATS2 = "{attack i32, defense i16, ready bool, rest spare9} from " + STATS1;
const std::string STATS3 = "{attack i32, defense i16, ready bool, mood enum_u8, bonus ?u32} from " + STATS2;
std::string city(const std::string& stats, const std::string& rest) {
    return "{id u64, name string, stats " + stats + ", squads [" + stats + "], heroes <u32 " + stats + ">, gates 2*" + stats +
           ", guest ?" + stats + ", " + rest + "}";
}
const std::string CITY1 = city(STATS1, "rest spare24");
const std::string CITY2 = city(STATS2, "walls u32, open bool, rest spare19") + " from " + CITY1;
const std::string CITY3 =
    city(STATS3, "walls u32, open bool, gap spare3, founded u64, reward {item u32, count u32}") + " from " + CITY2;

checker::Message describe(const City1*) { return checker::parse("test.City " + CITY1); }
checker::Message describe(const City2*) { return checker::parse("test.City " + CITY2); }
checker::Message describe(const City3*) { return checker::parse("test.City " + CITY3); }
checker::Message describe(const Score1*) { return checker::parse("test.Score {points [u32], rest spare8}"); }
checker::Message describe(const Score2*) {
    return checker::parse("test.Score {points [u32], round u32, rest spare4} from {points [u32], rest spare8}");
}

// The names only count the fields.
#define FIELDS(T, ...)                        \
    auto fields(const T& record) {            \
        const auto& [__VA_ARGS__] = record;   \
        return std::tie(__VA_ARGS__);         \
    }
FIELDS(Reward, a, b)
FIELDS(Stats1, a, b)
FIELDS(Stats2, a, b, c, d)
FIELDS(Stats3, a, b, c, d, e)
FIELDS(City1, a, b, c, d, e, f, g, h)
FIELDS(City2, a, b, c, d, e, f, g, h, i, j)
FIELDS(City3, a, b, c, d, e, f, g, h, i, j, k, l)
FIELDS(Score1, a, b)
FIELDS(Score2, a, b, c)

}  // namespace city

XBUFFER_RECORD(city::Reward, item, count)
XBUFFER_RECORD(city::Stats1, attack, rest)
XBUFFER_RECORD(city::Stats2, attack, defense, ready, rest)
XBUFFER_RECORD(city::Stats3, attack, defense, ready, mood, bonus)
XBUFFER_RECORD(city::City1, id, name, stats, squads, heroes, gates, guest, rest)
XBUFFER_RECORD(city::City2, id, name, stats, squads, heroes, gates, guest, walls, open, rest)
XBUFFER_RECORD(city::City3, id, name, stats, squads, heroes, gates, guest, walls, open, gap, founded, reward)
XBUFFER_RECORD(city::Score1, points, rest)
XBUFFER_RECORD(city::Score2, points, round, rest)
XBUFFER_EVOLVES(city::Stats2, city::Stats1)
XBUFFER_EVOLVES(city::Stats3, city::Stats2)
XBUFFER_EVOLVES(city::City2, city::City1)
XBUFFER_EVOLVES(city::City3, city::City2)
XBUFFER_EVOLVES(city::Score2, city::Score1)
XBUFFER_MESSAGE(city::City1, "test.City")
XBUFFER_MESSAGE(city::City2, "test.City")
XBUFFER_MESSAGE(city::City3, "test.City")
XBUFFER_CLIENT_MESSAGE(city::Score1, "test.Score")
XBUFFER_CLIENT_MESSAGE(city::Score2, "test.Score")
template <>
inline constexpr bool test::IS_MARKED<city::Score1> = true;
template <>
inline constexpr bool test::IS_MARKED<city::Score2> = true;

namespace {

using namespace city;
using checker::Verdict;
using test::Aligned, test::content_in, test::content_of, test::from_wire, test::packed, test::text_of, test::to_wire;

const lib::XReceiver<lib::XLink::untrusted> UNTRUSTED(test::LARGE_LIMIT);
const lib::XReceiver<lib::XLink::trusted> TRUSTED(test::LARGE_LIMIT);

// What a program leaves in every XSpare: 0, or now and then a byte if it wrote to them.
void fill_spare(const checker::Type& type, checker::Value& value, test::Random& random, bool written) {
    if (type.kind == checker::Kind::spare) {
        for (char& c : value.bytes) {
            c = static_cast<char>(written && random() % 64 == 0 ? random() % 4 : 0);
        }
    }
    for (std::size_t i = 0; i != value.parts.size(); ++i) {
        fill_spare(type.kind == checker::Kind::record ? *type.fields[i].type : type.entry ? *type.entry : *type.element,
                   value.parts[i], random, written);
    }
}

// Messages of a program with version FROM, in a program with version TO.
template <class FROM, class TO>
void exchange(test::Random& random, int messages) {
    static_assert(lib::fingerprint<FROM>() == lib::fingerprint<TO>());
    constexpr std::uint64_t FINGERPRINT = lib::fingerprint<FROM>();
    const checker::Message from = describe(static_cast<const FROM*>(nullptr));
    const checker::Message to = describe(static_cast<const TO*>(nullptr));
    EXPECT(checker::fingerprint(from) == FINGERPRINT);
    EXPECT(checker::fingerprint(to) == FINGERPRINT);
    int refused = 0;
    for (int i = 0; i != messages && test::gFailures == 0; ++i) {
        checker::Value content = checker::random_value(*from.root, random);
        const bool written = i % 2 != 0;
        fill_spare(*from.root, content, random, written);
        const std::string message = checker::pack(from, FINGERPRINT, content);
        lib::XBuffer<FROM> sender;
        REQUIRE(UNTRUSTED.load(sender, from_wire<FROM>(message)));
        EXPECT(content_in(sender) == content);

        // Only in an XSpare that a program has written to can be something that the later version does not take.
        const checker::Result expected = checker::check_compact(to, FINGERPRINT, message);
        EXPECT(expected.verdict == Verdict::ok || (expected.verdict == Verdict::damaged && written));
        const lib::XErrc code = expected.verdict == Verdict::ok ? lib::XErrc::ok : lib::XErrc::damaged;
        const Aligned bytes(from_wire<TO>(message));
        lib::XBuffer<TO> receiver;
        EXPECT(UNTRUSTED.load(receiver, bytes.bytes()).code() == code);
        lib::XBuffer<TO> reused;
        auto incoming = UNTRUSTED.prepare(reused, message.size());
        REQUIRE(incoming);
        std::copy_n(bytes.bytes().data(), message.size(), incoming.data());
        lib::XBuffer<TO> arrived;
        EXPECT(incoming.commit(arrived).code() == code);
        refused += code != lib::XErrc::ok;
        if (code != lib::XErrc::ok) {
            EXPECT(XBUFFER_DEBUG != 0 || TRUSTED.load(receiver, bytes.bytes()));
            continue;
        }
        const auto view = UNTRUSTED.template view<TO>(bytes.bytes());
        EXPECT(view && content_of(*view) == expected.content);
        // It goes on as it came, with the fields that this program does not know.
        EXPECT(content_in(receiver) == expected.content);
        EXPECT(to_wire<TO>(packed(receiver)) == message);
        test::verify_content(arrived, expected.content);

        // Between servers it travels as the image of the sender's memory.
        const lib::XWire wire = sender.borrow();
        REQUIRE(wire);
        const Aligned arrived_image(from_wire<TO>(to_wire<FROM>(std::string(text_of(wire)))));
        const lib::XBytes image = arrived_image.bytes();
        const auto image_view = TRUSTED.template view<TO>(image);
        EXPECT(image_view && content_of(*image_view) == expected.content);
        lib::XBuffer<TO> from_image;
        EXPECT(TRUSTED.load(from_image, image));
        test::verify_content(from_image, expected.content);
    }
    // As many have something there that it does take.
    std::printf("%d of %d messages refused for what is in an XSpare\n", refused, messages);
}

// A message on its way between servers, or from the archive of an old one into a new one.
template <class FROM, class TO>
void send(const lib::XBuffer<FROM>& from, lib::XBuffer<TO>& to) {
    REQUIRE(UNTRUSTED.load(to, from_wire<TO>(to_wire<FROM>(packed(from)))));
}

// An old program does not see the new fields, and does not lose them.
void fields_an_old_program_does_not_know() {
    lib::XBuffer<City1> old;
    EXPECT(old.edit([](City1& city) {
        city.id = 7;
        city.name = "Rome, before there was more to say about it";
        city.stats.attack = 10;
        city.squads.push_back({.attack = 20, .rest = {}});
        city.heroes[1].attack = 30;
        city.guest = Stats1{.attack = 40, .rest = {}};
    }));

    lib::XBuffer<City3> current;
    send(old, current);
    EXPECT(current.edit([](City3& city) {
        EXPECT(city.name == "Rome, before there was more to say about it");
        const auto is_unset = [](const Stats3& stats) {
            return stats.defense == 0 && !stats.ready && stats.mood == Mood::calm && !stats.bonus.has_value();
        };
        EXPECT(city.stats.attack == 10 && is_unset(city.stats));
        EXPECT(city.squads[0].attack == 20 && is_unset(city.squads[0]));
        EXPECT(city.heroes.find(1)->second.attack == 30 && is_unset(city.heroes.find(1)->second));
        EXPECT(city.guest->attack == 40 && is_unset(*city.guest));
        EXPECT(city.walls == 0 && !city.open && city.founded == 0 && city.reward.count == 0);
        city.stats.mood = Mood::angry;
        city.squads[0].bonus = 5;
        city.heroes[1].defense = -3;
        city.guest->ready = true;
        city.walls = 11;
        city.founded = 753;
        city.reward = {.item = 1, .count = 2};
    }));

    send(current, old);
    EXPECT(old.edit([](City1& city) {
        EXPECT(city.stats.attack == 10 && city.squads.size() == 1 && city.heroes.find(1)->second.attack == 30);
        city.name = "Rome, as an old program calls it, with a name that is too long for the place of the first";
        city.stats.attack = 12;
        for (int i = 0; i != 20; ++i) {  // the squads move to a larger block
            city.squads.push_back({.attack = i, .rest = {}});
        }
        city.heroes[0].attack = 1;  // and hero 1 to the next place
    }));

    send(old, current);
    current.read([](const City3& city) {
        EXPECT(city.stats.attack == 12 && city.stats.mood == Mood::angry);
        EXPECT(city.squads.size() == 21 && *city.squads[0].bonus == 5 && !city.squads[1].bonus.has_value());
        EXPECT(city.heroes.find(1)->second.defense == -3 && city.heroes.find(0)->second.defense == 0);
        EXPECT(city.guest->ready && city.walls == 11 && city.founded == 753 && city.reward.count == 2);
    });

    // A record that the old program writes as a whole has only what it knows.
    EXPECT(old.edit([](City1& city) { city.squads[0] = {.attack = 20, .rest = {}}; }));
    send(old, current);
    current.read([](const City3& city) { EXPECT(!city.squads[0].bonus.has_value() && city.squads[0].attack == 20); });
}

// Changes of a program with version FROM, as deltas to one with version TO and from there back to one with FROM.
template <class FROM, class TO>
void exchange_deltas(test::Random& random, int frames) {
    constexpr std::uint64_t FINGERPRINT = lib::fingerprint<FROM>();
    const checker::Message from = describe(static_cast<const FROM*>(nullptr));
    const checker::Message to = describe(static_cast<const TO*>(nullptr));
    checker::Value content = checker::random_value(*from.root, random);
    lib::XBuffer<FROM> buffer, end;
    lib::XBuffer<TO> between;
    lib::XDeltaSender<FROM> sender;
    lib::XDeltaReceiver<TO> receiver;
    lib::XDeltaSender<TO> next_sender;
    lib::XDeltaReceiver<FROM> next_receiver;
    std::string frame;
    for (int i = 0; i != frames && test::gFailures == 0; ++i) {
        const std::size_t field = random() % content.parts.size();
        content.parts[field] = checker::random_value(*from.root->fields[field].type, random);
        fill_spare(*from.root, content, random, false);
        const std::string message = checker::pack(from, FINGERPRINT, content);
        REQUIRE(UNTRUSTED.load(buffer, Aligned(from_wire<FROM>(message)).bytes()));
        REQUIRE(sender.next(buffer, frame));
        REQUIRE(receiver.apply(between, Aligned(frame).bytes(), test::LARGE_LIMIT));
        const checker::Result expected = checker::check_compact(to, FINGERPRINT, message);
        EXPECT(expected.verdict == Verdict::ok && content_in(between) == expected.content);

        // The fields that the program between them does not know arrive all the same.
        REQUIRE(next_sender.next(between, frame));
        REQUIRE(next_receiver.apply(end, Aligned(frame).bytes(), test::LARGE_LIMIT));
        EXPECT(content_in(end) == content);
    }
    test::verify_content(between, content_in(between));
    test::verify_content(end, content);
}

// Named changes of an old and of a new program, each to the other.
void transactions_and_deltas() {
    lib::XBuffer<City1> old;
    lib::XBuffer<City3> current;
    lib::XDeltaSender<City1> from_old;
    lib::XDeltaReceiver<City3> to_current;
    std::string frame;
    const auto send_old = [&] {
        REQUIRE(from_old.next(old, frame));
        REQUIRE(to_current.apply(current, Aligned(frame).bytes(), test::LARGE_LIMIT));
    };
    REQUIRE(from_old.transact(old, [](const City1& city, lib::XWriter& writer) {
        writer.write(city.name) = "a city with a name that has a block of its own";
        writer.append(city.squads).attack = 20;
        writer.entry(city.heroes, 1).attack = 30;
        return true;
    }));
    send_old();

    lib::XDeltaSender<City3> from_current;
    lib::XDeltaReceiver<City1> to_old;
    const auto send_current = [&] {
        REQUIRE(from_current.next(current, frame));
        REQUIRE(to_old.apply(old, Aligned(frame).bytes(), test::LARGE_LIMIT));
    };
    REQUIRE(from_current.transact(current, [](const City3& city, lib::XWriter& writer) {
        EXPECT(city.squads[0].attack == 20 && !city.squads[0].bonus.has_value() && city.founded == 0);
        writer.write(city.squads[0].bonus) = 5;
        writer.entry(city.heroes, 1).defense = -3;
        writer.write(city.founded) = 753;
        return true;
    }));
    send_current();
    EXPECT(to_wire<City1>(packed(old)) == to_wire<City3>(packed(current)));

    // The old program does not see what the new one wrote, so a refused transaction and one that moves elements keep it.
    EXPECT(from_old.transact(old, [](const City1& city, lib::XWriter& writer) {
        writer.write(city.squads[0]) = {.attack = 21, .rest = {}};
        writer.entry(city.heroes, 0).attack = 1;
        writer.erase(city.heroes, 1);
        return false;
    }).code() == lib::XErrc::refused);
    REQUIRE(from_old.transact(old, [](const City1& city, lib::XWriter& writer) {
        writer.write(city.squads[0].attack) = 21;
        writer.insert(city.squads, city.squads.begin()).attack = 19;
        writer.entry(city.heroes, 0).attack = 1;
        return true;
    }));
    from_old.restart();   // `current` was changed by its own program in between
    send_old();
    current.read([](const City3& city) {
        EXPECT(city.squads.size() == 2 && city.squads[0].attack == 19 && !city.squads[0].bonus.has_value());
        EXPECT(city.squads[1].attack == 21 && *city.squads[1].bonus == 5);
        EXPECT(city.heroes.size() == 2 && city.heroes.find(1)->second.attack == 30 && city.heroes.find(1)->second.defense == -3);
        EXPECT(city.founded == 753);
    });
    EXPECT(to_wire<City1>(packed(old)) == to_wire<City3>(packed(current)));
}

// What a program leaves in an XSpare is a field for a later one, which checks it on an untrusted link.
void bytes_in_a_spare() {
    lib::XBuffer<City1> old;
    EXPECT(old.edit([](City1& city) { city.stats.rest.bytes[2] = XSpare<12>::Byte{7}; }));  // where Stats2 has `ready`
    EXPECT(UNTRUSTED.load(old, packed(old)));
    const std::string message = from_wire<City2>(to_wire<City1>(packed(old)));
    lib::XBuffer<City2> later;
    EXPECT(UNTRUSTED.load(later, message).code() == lib::XErrc::damaged);
    // On a trusted one only debug builds look at it.
    EXPECT(TRUSTED.load(later, message).code() == (XBUFFER_DEBUG != 0 ? lib::XErrc::damaged : lib::XErrc::ok));
}

}  // namespace

int main(int argc, char** argv) {
    test::Random random(test::argument(argc, argv, 1, 1));
    const int messages = static_cast<int>(test::argument(argc, argv, 2, 300));
    exchange<City1, City1>(random, messages);
    exchange<City1, City2>(random, messages);
    exchange<City1, City3>(random, messages);
    exchange<City2, City1>(random, messages);
    exchange<City2, City3>(random, messages);
    exchange<City3, City1>(random, messages);
    exchange<City3, City2>(random, messages);
    exchange<Score1, Score2>(random, messages);
    exchange<Score2, Score1>(random, messages);
    exchange_deltas<City1, City2>(random, messages);
    exchange_deltas<City1, City3>(random, messages);
    exchange_deltas<City2, City1>(random, messages);
    exchange_deltas<City2, City3>(random, messages);
    exchange_deltas<City3, City1>(random, messages);
    exchange_deltas<City3, City2>(random, messages);
    exchange_deltas<Score1, Score2>(random, messages);
    exchange_deltas<Score2, Score1>(random, messages);
    fields_an_old_program_does_not_know();
    transactions_and_deltas();
    bytes_in_a_spare();
    return test::finish("test_evolution");
}
