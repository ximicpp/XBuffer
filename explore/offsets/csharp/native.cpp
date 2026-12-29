// The memory of a message with offsets for C#: a control block that tells C# where the memory is, and the calls for all that
// takes or gives up memory. Offsets.cs holds the same layouts.
#include "../message.hpp"

#include <cstddef>
#include <string>
#if defined(__AVX__)
#include <immintrin.h>   // .NET can leave the upper halves of the AVX registers in use, which makes SSE code slow
#define CLEAN_REGISTERS() _mm256_zeroupper()
#else
#define CLEAN_REGISTERS() static_cast<void>(0)
#endif

using namespace off;
struct Unit { u32 id, owner; std::int32_t x, y, hp; Text name; };
struct World { u64 tick; List<Unit> units; List<std::int32_t> scores; Map<u32, std::int32_t> quests; };
OFF_RECORD(Unit, id, owner, x, y, hp, name)
OFF_RECORD(World, tick, units, scores, quests)

struct Ctl {
    Bytes base, last_base;      // the first piece of memory and the last one
    u32 near8, from8, room8;    // the first ends here; the last begins here and has so much: bytes / 8
    u32 read, write;            // the number that views carry
    u32 end, room, unused;
    u64 chains;                 // sizes of which there are free blocks
    void* last;
};
struct Off : Message<World> {
    Ctl c{};
    Off() { c.read = c.write = 1; out(); }
    void out() {
        c.base = mBase; c.last_base = mLastBase; c.near8 = (u32)mNear; c.from8 = (u32)mLastFrom8; c.room8 = (u32)mLastRoom8;
        c.end = mEnd; c.room = mRoom; c.chains = mChains; c.last = mLast;
    }
    void in() { mEnd = c.end; }
    void next() { ++c.read; c.write = c.read; }
    u32 grow_list(Handle* h, u32 stride) { in(); room_for_one_slow(*h, stride); out(); return 0; }
    void reserve_list(Handle* h, u32 stride, u32 n) { in(); room_for(*h, stride, n); out(); }
    void text_set(Text* t, const char* s, u32 n) { in(); set_text(*t, {s, n}); out(); }
    void clear_units(List<Unit>* l) { in(); (*this)[*l].clear(); out(); }
    void clear_ints(List<std::int32_t>* l) { in(); (*this)[*l].clear(); out(); }
    void pop_unit(List<Unit>* l) { in(); (*this)[*l].pop_back(); out(); }
};
#define EXPORT extern "C" __attribute__((visibility("default")))
EXPORT Ctl* ob_new() { return &(new Off)->c; }
static Off* self(Ctl* c) { return reinterpret_cast<Off*>(reinterpret_cast<char*>(c) - offsetof(Off, c)); }
EXPORT void ob_grow(Ctl* c, Handle* h, u32 stride) { self(c)->grow_list(h, stride); }
EXPORT void ob_reserve(Ctl* c, Handle* h, u32 stride, u32 n) { self(c)->reserve_list(h, stride, n); }
EXPORT void ob_text(Ctl* c, Text* t, const char* s, u32 n) { self(c)->text_set(t, s, n); }
EXPORT void ob_clear_units(Ctl* c, List<Unit>* l) { self(c)->clear_units(l); }
EXPORT void ob_clear_ints(Ctl* c, List<std::int32_t>* l) { self(c)->clear_ints(l); }
EXPORT void ob_pop_unit(Ctl* c, List<Unit>* l) { self(c)->pop_unit(l); }
EXPORT int ob_load(Ctl* c, const char* m, u32 n, u32 full) {
    CLEAN_REGISTERS();
    Off* o = self(c);
    const Result r = full ? o->load<From::anyone>({m, n}) : o->load<From::our_servers>({m, n});
    o->next(); o->out();
    return r == Result::ok;
}
EXPORT const char* ob_bytes(Ctl* c, u32* n) {
    CLEAN_REGISTERS();
    Off* o = self(c);
    o->in();
    const std::string_view b = o->bytes();
    o->next(); o->out();
    *n = (u32)b.size();
    return b.data();
}
EXPORT const char* ob_pack(Ctl* c, u32* n) {
    CLEAN_REGISTERS();
    Off* o = self(c);
    o->in();
    static std::string out;
    static_cast<void>(o->pack(out));
    *n = (u32)out.size();
    return out.data();
}
EXPORT void ob_quests(Ctl* c) {
    Off* o = self(c); o->in();
    for (u32 i = 0; i < 1000; ++i) (*o)[(*o)->quests][i * 3] = i;
    o->out();
}
EXPORT void ob_nothing(Ctl*) {}
