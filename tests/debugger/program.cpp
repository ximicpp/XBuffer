// What a debugger shows (contrib/debugger): stops in stop(), where the test prints the values and compares the text
// (tests/debugger/check.py).
#include <xbuffer/xbuffer.hpp>

#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

struct Item {
    std::int32_t id = 0;
    XString name;
};
struct Extra {
    XMap<XString, XVector<std::int32_t>> by_name;   // with signposts: its entries are not in order
    XMap<std::uint16_t, float> numbers;             // without
    XOptional<XString> present, absent;
    XString inline_text, long_text, no_text;
    XVector<std::int32_t> many;
};
struct World {
    std::int32_t id = 0;
    XString name;
    XVector<Item> items;
    XMap<std::int32_t, Item> units;
    Extra extra;
};
XBUFFER_RECORD(Item, id, name)
XBUFFER_RECORD(Extra, by_name, numbers, present, absent, inline_text, long_text, no_text, many)
XBUFFER_RECORD(World, id, name, items, units, extra)
XBUFFER_MESSAGE(World, "test.debugger.World")

#if defined(_MSC_VER)
__declspec(noinline)
#else
[[gnu::noinline]]
#endif
void stop(int step) {
    std::printf("step %d\n", step);
}

// A head as a damaged image could hold it: a printer must refuse it, or it leads to memory that is not there.
struct Head {
    std::uint32_t low, high, size;
};

int main() {
    XBuffer<World> buffer(1 << 20), none(1 << 20);
    const XStatus done = buffer.edit([](World& w) {
        w.id = 1;
        w.name = "a name that is long enough";
        Item& sword = w.items.emplace_back();
        sword.id = 10;
        sword.name = "sword";
        w.items.emplace_back().name = "a shield with a longer name";
        w.units[9].id = 90;
        w.units[7].name = "seven";
        w.units[8].id = 80;
        Extra& e = w.extra;
        e.by_name["two"].push_back(21);
        e.by_name["two"].push_back(22);
        e.by_name["one"].push_back(11);
        e.numbers[3] = 3.5f;
        e.numbers[1] = 1.5f;
        e.present = "here";
        e.inline_text = "ten bytes!";
        e.long_text = std::string(1000, 'x');
        for (int i = 0; i < 1000; ++i) e.many.push_back(i);
    });
    const Head bad_word{4, 0, 1000}, bad_size{65, 0, 0x7ffffff0}, bad_inline{2 + 4 * 11, 0, 0};
    const Head nowhere{0x7ffffff1, 0x1000, 100}, inline_vector{6, 0, 0};
    [[maybe_unused]] const auto& s_word = reinterpret_cast<const XString&>(bad_word);
    [[maybe_unused]] const auto& s_inline = reinterpret_cast<const XString&>(bad_inline);
    [[maybe_unused]] const auto& s_nowhere = reinterpret_cast<const XString&>(nowhere);
    [[maybe_unused]] const auto& v_size = reinterpret_cast<const XVector<Item>&>(bad_size);
    [[maybe_unused]] const auto& v_inline = reinterpret_cast<const XVector<Item>&>(inline_vector);
    [[maybe_unused]] const auto& v_nowhere = reinterpret_cast<const XVector<Item>&>(nowhere);
    const World* root = nullptr;
    buffer.read([&](const World& world) { root = &world; });
    const World& w = *root;
    stop(1);
    const bool used = w.id == 1 && none.size_bytes() != 0;
    static_cast<void>(buffer.clear());
    stop(2);
    return done && used ? 0 : 1;
}
