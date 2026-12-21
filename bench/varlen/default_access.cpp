// Executable example and compile-failure probes. See G15.md.
#include "xbuffer.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
using namespace xbuffer;
struct Entry { int value{}; };
struct State { int count{}; XString name; XVector<Entry> entries; };
XBUFFER_RECORD(Entry, value)
XBUFFER_RECORD(State, count, name, entries)
XBUFFER_REGISTER_SCHEMA_NAME(State, "sample.default.State")
using Buffer = XBuffer<State>;
static void check(bool ok) { if (!ok) std::abort(); }

int main() {
    auto b = Buffer::create();
    auto root = b.root();
    root.count() = 7;
    auto entries = root.entries();
    check(entries.reserve(4));
    entries.emplace_back().value() = 11;
    entries.emplace_back().value() = 22;
    auto second = entries[1];  // position 1, not a permanent object ID
    check(root.name().assign(std::string(160, 'n')));

#if defined(RETURN_POINTER)
    b.read([](const State& s) { return &s.count; });
#elif defined(RETURN_REFERENCE)
    b.read([](const State& s) -> const State& { return s; });
#elif defined(RETURN_VIEW)
    b.read([](const State& s) { return s.name.view(); });
#elif defined(RETURN_SPAN)
    b.read([](const State& s) { return std::span{s.entries.data(), s.entries.size()}; });
#elif defined(EDIT_RESULT)
    b.edit([](State& s) { return &s; });
#elif defined(READ_MUTATE)
    b.read([](const State& s) { s.count = 0; });
#else
    // Value result. Borrowed pointers stay inside the callback.
    check(b.read([](const State& s) {
        const Entry* p = s.entries.data();
        return p[0].value + p[1].value;
    }) == 33);
    check(b.edit([&](State& s) {
        auto* scalar = &s.count;
        auto& first = s.entries[0];
        const auto text = s.name.view();
        check(b.grow(65536));
        check(scalar == &s.count && &first == &s.entries[0] && first.value == 11);
        check(b.set_maximum_capacity(8000000).code() == XErrc::borrowed);
        s.entries.reserve(8192);   // discard the old element borrow
        check(text.data() == s.name.view().data() && text[50] == 'n');
        *scalar += 1;
    }));
    check(root.count().get() == 8 && second.value().get() == 22);
    check(entries.insert(0, Entry{5}) && second.value().get() == 11);
    check(entries.erase(0) && second.value().get() == 22);
    check(entries.erase(1) && !second.valid());
    entries.emplace_back().value() = 33;
    check(second.valid() && second.value().get() == 33);

    // Advanced inspection only, no borrow kept across a change.
    check(b.plain_root().entries.size() == 2);
    auto status = b.transact([](auto r) {
        r.count() = 99;
        (void)r.entries().erase(0);
        return false;
    });
    check(!status && root.count().get() == 8 && second.value().get() == 33);
    check(b.relayout() && second.value().get() == 33);
    check(b.set_maximum_capacity(8000000) && !root.valid() && !second.valid());
    check(b.root().count().get() == 8);
    auto wire = b.save_verified();
    auto before = b.root();
    check(b.raw().try_reload_verified<State>(wire).has_value() && !before.valid());
    auto after = b.root();
    auto reset = b.reset();
    check(!after.valid() && reset.valid() && reset.count().get() == 0);
    std::puts("default access OK");
#endif
}
