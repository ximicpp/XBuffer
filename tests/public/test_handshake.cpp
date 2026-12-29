// The handshake: which messages two programs find that they cannot exchange, the bytes of a hello, and damaged ones, which
// a second reader in this file has to judge in the same way.
//
//   test_handshake [SEED [HELLOS]]     best with the address and undefined behaviour sanitizers
#include "support.hpp"

#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace shop {

// One line of versions: Item1, Item2, Item3. OtherItem2 and OtherItem3 took other fields from the same XSpare.
struct Item1 {
    std::uint32_t id;
    xbuffer::XSpare<12> rest;
};
struct Item2 {
    std::uint32_t id;
    std::uint32_t price;
    xbuffer::XSpare<8> rest;
};
struct Item3 {
    std::uint32_t id;
    std::uint32_t price;
    std::uint32_t stock;
    float weight;
};
struct OtherItem2 {
    std::uint32_t id;
    std::uint32_t color;
    xbuffer::XSpare<8> rest;
};
struct OtherItem3 {
    std::uint32_t id;
    std::uint32_t price;
    std::uint32_t stock;
    std::int32_t weight;  // not a float
};

// A message whose items have a version of their own, wherever they stand.
template <class Item>
struct Order {
    std::uint64_t id;
    xbuffer::XVector<std::array<Item, 2>> pairs;
    xbuffer::XMap<std::uint32_t, Item> gifts;
};
// A record that has no XSpare left can be a key, and then the keys and the values have added the same fields.
template <class Item>
struct Exchange {
    xbuffer::XMap<OtherItem3, Item> offers;
};
struct Login {
    xbuffer::XString name;
};
struct LoginWithToken {
    xbuffer::XString name;
    std::uint64_t token;
};
struct Logout {
    std::uint32_t reason;
};

}  // namespace shop

XBUFFER_RECORD(shop::Item1, id, rest)
XBUFFER_RECORD(shop::Item2, id, price, rest)
XBUFFER_RECORD(shop::Item3, id, price, stock, weight)
XBUFFER_RECORD(shop::OtherItem2, id, color, rest)
XBUFFER_RECORD(shop::OtherItem3, id, price, stock, weight)
XBUFFER_EVOLVES(shop::Item2, shop::Item1)
XBUFFER_EVOLVES(shop::Item3, shop::Item2)
XBUFFER_EVOLVES(shop::OtherItem2, shop::Item1)
XBUFFER_EVOLVES(shop::OtherItem3, shop::Item2)
XBUFFER_MESSAGE(shop::Item1, "shop.Item")
XBUFFER_MESSAGE(shop::Item2, "shop.Item")
XBUFFER_MESSAGE(shop::Item3, "shop.Item")
XBUFFER_MESSAGE(shop::OtherItem2, "shop.Item")
XBUFFER_MESSAGE(shop::OtherItem3, "shop.Item")

#define ORDER(ITEM)                                        \
    XBUFFER_RECORD(shop::Order<ITEM>, id, pairs, gifts)    \
    XBUFFER_MESSAGE(shop::Order<ITEM>, "shop.Order")
ORDER(shop::Item1)
ORDER(shop::Item2)
ORDER(shop::Item3)
ORDER(shop::OtherItem2)
ORDER(shop::OtherItem3)

#define EXCHANGE(ITEM)                            \
    XBUFFER_RECORD(shop::Exchange<ITEM>, offers)  \
    XBUFFER_MESSAGE(shop::Exchange<ITEM>, "shop.Exchange")
EXCHANGE(shop::Item1)
EXCHANGE(shop::Item2)
EXCHANGE(shop::Item3)
EXCHANGE(shop::OtherItem2)
EXCHANGE(shop::OtherItem3)

XBUFFER_RECORD(shop::Login, name)
XBUFFER_RECORD(shop::LoginWithToken, name, token)
XBUFFER_RECORD(shop::Logout, reason)
XBUFFER_MESSAGE(shop::Login, "shop.Login")
XBUFFER_MESSAGE(shop::LoginWithToken, "shop.Login")
XBUFFER_MESSAGE(shop::Logout, "shop.Logout")

namespace {

using namespace shop;
using xbuffer::XErrc;
using Names = std::vector<std::string_view>;

// The bytes in memory of just their size, so that a sanitizer sees a read behind them.
class Bytes {
public:
    explicit Bytes(std::string_view bytes) : mBytes(new std::byte[bytes.size()]), mSize(bytes.size()) {
        std::copy_n(reinterpret_cast<const std::byte*>(bytes.data()), mSize, mBytes.get());
    }
    operator xbuffer::XBytes() const { return {mBytes.get(), mSize}; }

private:
    std::unique_ptr<std::byte[]> mBytes;
    std::size_t mSize;
};

template <class... Ts>
struct Program {
    static std::string hello() { return xbuffer::handshake_hello<Ts...>(); }
    static XErrc check(std::string_view hello, Names* different = nullptr) {
        return xbuffer::handshake_check<Ts...>(Bytes(hello), different).code();
    }
};

// Both ends find the same.
template <class A, class B>
void meet(A, B, const Names& expected) {
    const XErrc code = expected.empty() ? XErrc::ok : XErrc::wrong_type;
    Names different{"from the call before"};
    EXPECT(A::check(B::hello(), &different) == code);
    EXPECT(different == expected);
    EXPECT(A::check(B::hello()) == code);
    different = {"from the call before"};
    EXPECT(B::check(A::hello(), &different) == code);
    std::sort(different.begin(), different.end());
    EXPECT(different == expected);
}

void two_programs() {
    meet(Program<Login, Logout>(), Program<Login, Logout>(), {});
    meet(Program<Login, Logout>(), Program<Logout, Login>(), {});
    meet(Program<Login>(), Program<Logout>(), {});  // each knows a message that the other does not have
    meet(Program<Login>(), Program<>(), {});
    meet(Program<>(), Program<>(), {});
    meet(Program<Login, Logout>(), Program<LoginWithToken, Logout>(), {"shop.Login"});
    meet(Program<Login, Order<Item2>, Logout>(), Program<Logout, Order<OtherItem2>, LoginWithToken>(),
         {"shop.Login", "shop.Order"});
}

// Equal fingerprints say that two versions have the same beginning, not that they follow each other.
template <template <class> class In>
void versions(const Names& name) {
    static_assert(xbuffer::fingerprint<In<Item1>>() == xbuffer::fingerprint<In<Item3>>());
    static_assert(xbuffer::fingerprint<In<Item2>>() == xbuffer::fingerprint<In<OtherItem2>>());
    static_assert(xbuffer::fingerprint<In<Item3>>() == xbuffer::fingerprint<In<OtherItem3>>());
    const auto pair = [&]<class A, class B>(A, B, bool one_line) {
        meet(Program<In<A>>(), Program<In<B>>(), one_line ? Names{} : name);
    };
    const Item1 v1{};
    const Item2 v2{};
    const Item3 v3{};
    const OtherItem2 other2{};
    const OtherItem3 other3{};
    pair(v1, v1, true);
    pair(v1, v2, true);
    pair(v1, v3, true);
    pair(v2, v3, true);
    pair(v3, v3, true);
    pair(v1, other2, true);
    pair(v1, other3, true);
    pair(v2, other3, true);
    pair(v2, other2, false);  // a price is no color
    pair(v3, other2, false);
    pair(other2, other3, false);
    pair(v3, other3, false);  // one field, two types
}
template <class T>
using Itself = T;

void bytes_of_a_hello() {
    using Ours = Program<Logout, Item2>;
    const auto number = [](std::uint64_t value, int bytes) {
        std::string out;
        for (int i = 0; i != bytes; ++i) {
            out += static_cast<char>(value >> 8 * i);
        }
        return out;
    };
    // FNV-1a over the path to the field that Item2 added: name, kind, offset, size.
    std::uint64_t price = 0xcbf2'9ce4'8422'2325;
    for (const char c : std::string("\5\0price\1\4\0\0\0\4\0\0\0", 16)) {
        price = (price ^ static_cast<unsigned char>(c)) * 0x100'0000'01b3;
    }
    const std::string mark = std::string("XH\1\1", 4);
    const std::string expected = mark + number(2, 4) +                                                                  //
                                 "\13shop.Logout" + number(xbuffer::fingerprint<Logout>(), 8) + number(0, 4) +          //
                                 "\11shop.Item" + number(xbuffer::fingerprint<Item2>(), 8) + number(1, 4) + number(price, 8);
    EXPECT(Ours::hello() == expected);
    EXPECT(Program<>::hello() == mark + number(0, 4));

    // A program of another message format can exchange none of the messages that both know.
    std::string other = Ours::hello();
    other[3] = 2;
    Names different;
    EXPECT(Ours::check(other, &different) == XErrc::wrong_type);
    EXPECT(different == Names{"shop.Logout", "shop.Item"});
    EXPECT(Program<Login>::check(other, &different) == XErrc::ok);
    EXPECT(different.empty());
}

// ---------------------------------------------------------------- damaged ones

struct Heard {
    std::string name;
    std::uint64_t type;
    std::vector<std::uint64_t> added;
};

// Says what handshake_check() has to return, slowly and without looking at its code.
class Judge {
public:
    explicit Judge(std::string_view hello) : mRest(hello) {
        const std::string mark = take(4);
        mSameFormat = mark.size() == 4 && mark[3] == 1;
        mGood = mark.substr(0, 3) == "XH\1";
        for (std::uint64_t n = number(4); mGood && n != 0; --n) {
            Heard message;
            message.name = take(number(1));
            message.type = number(8);
            for (std::uint64_t k = number(4); mGood && k != 0; --k) {
                const std::uint64_t hash = number(8);
                mGood = mGood && (message.added.empty() || message.added.back() < hash);
                message.added.push_back(hash);
            }
            mGood = mGood && !message.name.empty() &&
                    std::all_of(message.name.begin(), message.name.end(), [](char c) { return c > ' ' && c <= '~'; });
            mHeard.push_back(std::move(message));
        }
        mGood = mGood && mRest.empty();
    }
    XErrc check(const std::vector<Heard>& ours, std::vector<std::string>& different) const {
        if (!mGood) {
            return XErrc::damaged;
        }
        for (const Heard& mine : ours) {
            const bool differs = std::any_of(mHeard.begin(), mHeard.end(), [&](const Heard& theirs) {
                return theirs.name == mine.name &&
                       !(mSameFormat && theirs.type == mine.type && follow(mine.added, theirs.added));
            });
            if (differs) {
                different.push_back(mine.name);
            }
        }
        return different.empty() ? XErrc::ok : XErrc::wrong_type;
    }
    const std::vector<Heard>& heard() const { return mHeard; }

private:
    static bool follow(const std::vector<std::uint64_t>& a, const std::vector<std::uint64_t>& b) {
        return std::includes(a.begin(), a.end(), b.begin(), b.end()) ||
               std::includes(b.begin(), b.end(), a.begin(), a.end());
    }
    std::string take(std::uint64_t bytes) {
        mGood = mGood && bytes <= mRest.size();
        const std::string result(mRest.substr(0, mGood ? static_cast<std::size_t>(bytes) : 0));
        mRest.remove_prefix(result.size());
        return result;
    }
    std::uint64_t number(int bytes) {
        const std::string text = take(static_cast<std::uint64_t>(bytes));
        std::uint64_t value = 0;
        for (std::size_t i = 0; i != text.size(); ++i) {
            value |= std::uint64_t{static_cast<unsigned char>(text[i])} << 8 * i;
        }
        return value;
    }

    std::string_view mRest;
    bool mGood = true;
    bool mSameFormat = false;
    std::vector<Heard> mHeard;
};

void damaged_hellos(test::Random& random, int hellos) {
    using Ours = Program<Login, Order<Item3>, Item2, Logout>;
    const std::string mine = Ours::hello();
    const std::vector<Heard> ours = Judge(mine).heard();
    REQUIRE(ours.size() == 4);
    EXPECT(ours[1].added.size() == 6);  // three fields in the pairs, and three in the gifts
    EXPECT(ours[2].added.size() == 1);

    const auto compare = [&](const std::string& hello) {
        std::vector<std::string> expected;
        const XErrc code = Judge(hello).check(ours, expected);
        Names different{"from the call before"};
        EXPECT(Ours::check(hello, &different) == code);
        EXPECT(std::equal(different.begin(), different.end(), expected.begin(), expected.end()));
        return code;
    };
    EXPECT(compare(mine) == XErrc::ok);
    for (std::size_t size = 0; size != mine.size(); ++size) {
        test::gWhere = "the first " + std::to_string(size) + " bytes";
        EXPECT(compare(mine.substr(0, size)) == XErrc::damaged);
    }
    EXPECT(compare(mine + 'x') == XErrc::damaged);

    const std::string others[] = {mine, Program<Item3, LoginWithToken, Order<OtherItem2>>::hello(),
                                  Program<Order<Item2>, Item1, Item1, Logout>::hello()};
    int counts[3] = {};
    for (int i = 0; i != hellos && test::gFailures == 0; ++i) {
        test::gWhere = "hello " + std::to_string(i);
        std::string hello = others[random() % 3];
        for (std::uint64_t changes = 1 + random() % 2; changes != 0; --changes) {
            const std::size_t at = random() % hello.size();
            switch (random() % 6) {
            case 0:
                hello[at] = static_cast<char>(random());
                break;
            case 1:
                hello[at] = static_cast<char>(hello[at] ^ 1 << random() % 8);
                break;
            case 2:  // a number that is far too large
                hello.replace(at, 4, "\xff\xff\xff\xff");
                break;
            case 3:
                hello.erase(at, 1 + random() % 8);
                break;
            case 4: {  // two hashes change places, or two parts of anything else
                const std::size_t other = random() % hello.size();
                const std::string a = hello.substr(at, 8);
                const std::string b = hello.substr(other, 8);
                if (a.size() == 8 && b.size() == 8) {
                    hello.replace(at, 8, b).replace(other, 8, a);
                }
                break;
            }
            default: {
                const std::size_t from = random() % hello.size();
                hello.insert(at, hello.substr(from, 1 + random() % 8));
            }
            }
            if (hello.empty()) {
                break;
            }
        }
        const XErrc code = compare(hello);
        ++counts[code == XErrc::ok ? 0 : code == XErrc::wrong_type ? 1 : 2];
    }
    test::gWhere.clear();
    std::printf("changed hellos: %d ok, %d wrong_type, %d damaged\n", counts[0], counts[1], counts[2]);
}

// It costs no more than one look at every byte, whatever the numbers in it say.
void far_too_many() {
    std::string hello = Program<Item3>::hello();
    hello.replace(hello.size() - 28, 4, "\xff\xff\xff\xff");  // the number of added fields
    EXPECT(Program<Item3>::check(hello) == XErrc::damaged);
    hello = Program<Item3>::hello();
    hello.replace(4, 4, "\xff\xff\xff\xff");  // the number of messages
    EXPECT(Program<Item3>::check(hello) == XErrc::damaged);
}

}  // namespace

int main(int argc, char** argv) {
    test::Random random(test::argument(argc, argv, 1, 1));
    const int hellos = static_cast<int>(test::argument(argc, argv, 2, 100'000));
    two_programs();
    versions<Itself>({"shop.Item"});
    versions<Order>({"shop.Order"});
    versions<Exchange>({"shop.Exchange"});
    bytes_of_a_hello();
    damaged_hellos(random, hellos);
    far_too_many();
    return test::finish("test_handshake");
}
