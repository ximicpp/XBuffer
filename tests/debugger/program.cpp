// What a debugger shows (contrib/debugger): stops in stop(), where the test
// prints the values and compares the text (tests/debugger/check.py).
#include "xbuffer.hpp"
#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

struct Item {
    std::int32_t id{};
    XString name;
};
struct Extra {
    XSet<std::int32_t> set;
    XMap<XString, XVector<std::int32_t>> by_name;
    XOptional<XString> present, absent;
    XVariant<std::int32_t, double, XVariantSpare<16>> held, empty;
    XString inline_text, long_text, no_text;
    XVector<std::int32_t> many;
    std::int32_t array[3]{};
};
struct World {
    std::int32_t id{};
    XString name;
    XVector<Item> items;
    XMap<std::int32_t, Item> units;
    Extra extra;
};
XBUFFER_RECORD(Item, id, name)
XBUFFER_RECORD(Extra, set, by_name, present, absent, held, empty, inline_text, long_text, no_text, many, array)
XBUFFER_RECORD(World, id, name, items, units, extra)

#if defined(_MSC_VER)
__declspec(noinline)
#else
[[gnu::noinline]]
#endif
void stop(int step) { std::printf("step %d\n", step); }

int main() {
    auto buffer = XBuffer<World>::create(4096);
    XBuffer<World> none;
    (void)buffer.edit([](World& w) {
        w.id = 1;
        w.name = "a name that is long enough";
        auto& sword = w.items.emplace_back();
        sword.id = 10;
        sword.name = "sword";
        w.items.emplace_back().name = "a shield with a longer name";
        w.units[7].name = "seven";
        w.units[9].id = 90;
        Extra& e = w.extra;
        e.set.insert(3);
        e.set.insert(1);
        e.by_name["one"].push_back(11);
        e.by_name["two"].push_back(21);
        e.by_name["two"].push_back(22);
        e.present = "here";
        e.held = 2.5;
        e.inline_text = "ten bytes!";
        e.long_text = std::string(1000, 'x');
        for (int i = 0; i < 1000; ++i) e.many.push_back(i);
        e.array[1] = 5;
    });
    XRef<World> root = buffer.root();
    auto field = root.name();
    auto element = root.items()[1];
    auto element_name = root.items()[1].name();
    auto missing = root.items()[5];
    auto keyed = root.units().find(7);
    // Heads as a damaged image could hold them: sizes and offsets that a
    // printer must refuse or that lead to memory that is not there.
    struct Heads {
        std::int32_t offset;
        std::uint32_t size, capacity;
    };
    Heads bad_size{64, 1000, 10}, bad_offset{0, 4, 8}, bad_inline{0, 0, 0xFF000000u};
    Heads huge{64, 0x7FFFFFF0u, 0x7FFFFFF0u}, nowhere{0x7FFFFFF0, 100, 100};
    const XString& s_size = reinterpret_cast<const XString&>(bad_size);
    const XString& s_offset = reinterpret_cast<const XString&>(bad_offset);
    const XString& s_inline = reinterpret_cast<const XString&>(bad_inline);
    const XString& s_nowhere = reinterpret_cast<const XString&>(nowhere);
    const XVector<Item>& v_size = reinterpret_cast<const XVector<Item>&>(bad_size);
    const XVector<Item>& v_huge = reinterpret_cast<const XVector<Item>&>(huge);
    const XVector<Item>& v_nowhere = reinterpret_cast<const XVector<Item>&>(nowhere);
    const World& w = buffer.plain_root();
    stop(1);
    (void)buffer.edit([](World&) { XVector<std::int32_t>().push_back(1); });   // outside a buffer: fails
    stop(2);
    buffer.reset();
    stop(3);
    return w.id == 0 && !field.valid() && !element.valid() && !element_name.valid() && !missing.valid() &&
                   !keyed.valid() && !none.has_root() && &s_size && &s_offset && &s_inline && &s_nowhere && &v_size &&
                   &v_huge && &v_nowhere ? 0 : 1;
}
