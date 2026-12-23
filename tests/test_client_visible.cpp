// XBUFFER_CLIENT_VISIBLE (docs/DEPLOYMENT.md section 4.1): no send of a marked
// type that compiles carries a value the object no longer holds.
//
// Every value stored is a random token, given out once. Random edits (plain
// writes in edit(), proxies, transactions that commit or roll back, reset,
// clone, relayout) change an object with every kind of container; after each
// round no message may contain a token the object does not hold. The build
// picks the sends:
//   - by default save_compact only (string, span, at an offset, composed). The
//     other sends do not compile (tests/client_visible/send_fail.cpp). An
//     unmarked type with the same content shows that the search finds the old
//     tokens which the image holds, and that relayout() removes them;
//   - with XBUFFER_SCRUB=1 (test_client_visible_scrub) also save_verified,
//     borrow_wire, save_delta, saves inside the scope that made the change,
//     and what a server that received the object sends on.
// A client that only receives compiles in both, whatever the padding.
//
//   test_client_visible [objects]     (default 400, 40 rounds each)
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../xbuffer_receiver.hpp"
#include "../xbuffer_hash_map.hpp"
#include "support/le_bytes.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <vector>

using namespace xbuffer;

namespace {
constexpr bool scrubbed =
    detail::scrub_popped && detail::scrub_erased && detail::scrub_reset && detail::scrub_padding;
}

namespace visible {
using Token = std::uint64_t;
struct Hit { Token by{}; Token amount{}; };
struct Buff { Token id{}; };
struct Unit {
    Token id{};
    XString name;
    XVector<Token> items;
    XOptional<XString> title;
    XOptional<Token> rank;
    XVariant<Hit, Buff> last;
    std::array<Token, 2> pos{};
};
// A map's value: with XString alone the entry would have 4 bytes of padding,
// which only XBUFFER_SCRUB=1 zeroes (it is used there).
struct Label { XString text; XSpare<4> spare{}; };
using Name = std::conditional_t<scrubbed, XString, Label>;
struct Content {
    Token tick{};
    XVector<Unit> units;
    XMap<Token, Token> scores;
    XMap<Token, Name> names;
    XSet<Token> seen;
    XHashMap<Token, Name> by_id;
    XString motd;
    XSpare<4> spare{};
};
struct World { Content content; };       // clients receive it
struct Internal { Content content; };    // not marked
struct Received {                        // marked, padded: this program does not send it
    std::uint32_t zone{};
    XMap<std::uint32_t, Token> scores;
    std::uint8_t flags{};
};
} // namespace visible
XBUFFER_RECORD(visible::Hit, by, amount)
XBUFFER_RECORD(visible::Buff, id)
XBUFFER_RECORD(visible::Unit, id, name, items, title, rank, last, pos)
XBUFFER_RECORD(visible::Label, text, spare)
XBUFFER_RECORD(visible::Content, tick, units, scores, names, seen, by_id, motd, spare)
XBUFFER_RECORD(visible::World, content)
XBUFFER_RECORD(visible::Internal, content)
XBUFFER_RECORD(visible::Received, zone, scores, flags)
XBUFFER_REGISTER_SCHEMA_NAME(visible::World, "test.client_visible.World")
XBUFFER_REGISTER_SCHEMA_NAME(visible::Internal, "test.client_visible.Internal")
XBUFFER_REGISTER_SCHEMA_NAME(visible::Received, "test.client_visible.Received")
XBUFFER_CLIENT_VISIBLE(visible::World)
XBUFFER_CLIENT_VISIBLE(visible::Received)

namespace {
using visible::Content;
using visible::Token;
using visible::Unit;

constexpr std::size_t maximum = 4u << 20;

// Tokens: 64 random bits, except that k * token has fixed top bits. The search
// tests that before it looks a value up; bytes of the wire's own structure
// (lengths, offsets, run headers) do not pass it.
constexpr std::uint64_t k = 0x9E3779B97F4A7C15u;
constexpr std::uint64_t inverse(std::uint64_t a) {
    std::uint64_t x = a;
    for (int i = 0; i < 6; ++i) x *= 2 - a * x;
    return x;
}
static_assert(k * inverse(k) == 1);
constexpr bool looks_like_token(std::uint64_t v) { return (v * k) >> 48 == 0xA5C3u; }

std::mt19937_64 token_source(99);
std::unordered_set<Token> issued;
Token token() {
    const Token t = ((token_source() >> 16) | (std::uint64_t{0xA5C3} << 48)) * inverse(k);
    issued.insert(t);
    return t;
}
// A string's bytes are tokens too.
std::string text(unsigned tokens) {
    std::string s;
    while (tokens--) s += xbuffer_test::le_bytes(token());
    return s;
}
std::uint64_t load(const char* p) {
    std::uint64_t v = 0;
    for (int i = 8; i--;) v = v << 8 | static_cast<unsigned char>(p[i]);
    return v;
}

struct Held {
    std::unordered_set<Token> tokens;
    void add(Token t) { tokens.insert(t); }
    void add(const visible::Label& l) { add(l.text); }
    void add(const XString& s) {   // at any offset: append() comes after "x" too
        const std::string_view v = s.view();
        for (std::size_t i = 0; i + 8 <= v.size(); ++i) add(load(v.data() + i));
    }
    explicit Held(const Content& c) {
        add(c.tick);
        add(c.motd);
        for (const Unit& u : c.units) {
            add(u.id);
            add(u.name);
            for (Token t : u.items) add(t);
            if (u.title) add(*u.title);
            if (u.rank) add(*u.rank);
            if (const auto* hit = u.last.get_if<visible::Hit>()) add(hit->by), add(hit->amount);
            if (const auto* buff = u.last.get_if<visible::Buff>()) add(buff->id);
            for (Token t : u.pos) add(t);
        }
        for (const auto& [key, value] : c.scores) add(key), add(value);
        for (const auto& [key, value] : c.names) add(key), add(value);
        for (Token t : c.seen) add(t);
        for (const auto& [key, value] : c.by_id) add(key), add(value);
    }
};

// Tokens in the message that the object does not hold.
std::size_t old_tokens(std::string_view wire, const Held& held) {
    std::size_t found = 0;
    for (std::size_t i = 0; i + 8 <= wire.size(); ++i) {
        const std::uint64_t v = load(wire.data() + i);
        if (looks_like_token(v) && issued.contains(v) && !held.tokens.contains(v)) ++found;
    }
    return found;
}

int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    if (++failures <= 20) std::fprintf(stderr, "FAIL: %s\n", what);
}
void clean(std::string_view wire, const Held& held, const char* what) {
    if (const std::size_t n = old_tokens(wire, held)) {
        if (++failures <= 20) std::fprintf(stderr, "FAIL: %s: %zu old values in %zu bytes\n", what, n, wire.size());
    }
}

std::mt19937 rng(7);
unsigned below(std::size_t n) { return static_cast<unsigned>(rng() % n); }

template<class Value>
XString& string_of(Value& v) {
    if constexpr (scrubbed) return v;
    else return v.text;
}
template<class Ref>
auto string_ref(Ref r) {
    if constexpr (scrubbed) return r;
    else return r.text();
}

// One change through references (edit(), or an object of its own).
void change(Content& c) {
    Unit* unit = c.units.empty() ? nullptr : &c.units[below(c.units.size())];
    switch (below(34)) {
        case 0: case 1: case 2: case 3: {
            Unit& u = c.units.emplace_back();
            u.id = token();
            u.name = text(1 + below(5));
            u.pos = {token(), token()};
            break;
        }
        case 4: if (unit) c.units.pop_back(); break;
        case 5: if (unit) c.units.erase(c.units.begin() + below(c.units.size())); break;
        case 6: if (unit) c.units.insert(c.units.begin() + below(c.units.size()), Unit{})->id = token(); break;
        case 7: if (unit) c.units.sort({}, &Unit::id); break;
        case 8: if (unit) c.units.swap(below(c.units.size()), below(c.units.size())); break;
        case 9: if (unit) c.units.rotate(below(c.units.size())); break;
        case 10: if (unit && below(4) == 0) c.units.clear(); break;
        case 11: case 12: if (unit) for (unsigned i = below(9); i--;) unit->items.push_back(token()); break;
        case 13: if (unit) unit->items.resize(below(4)); break;
        case 14: if (unit) unit->name = text(below(7)); break;
        case 15: if (unit) unit->name = std::string_view("x"); break;
        case 16: if (unit) unit->name.append(text(1 + below(2))); break;
        case 17: if (unit) unit->title.emplace() = text(1 + below(4)); break;
        case 18: if (unit) unit->title.reset(); break;
        case 19: if (unit) unit->rank = token(); break;
        case 20: if (unit) unit->rank.reset(); break;
        case 21: if (unit) unit->last = visible::Hit{token(), token()}; break;
        case 22: if (unit) unit->last = visible::Buff{token()}; break;
        case 23: if (unit) unit->last.reset(); break;
        case 24: c.scores[token()] = token(); break;
        case 25: if (!c.scores.empty()) c.scores.erase(c.scores.begin()->first); break;
        case 26: string_of(c.names[token()]) = text(1 + below(4)); break;
        case 27: if (!c.names.empty()) c.names.erase(c.names.begin()->first); break;
        case 28: c.seen.insert(token()); break;
        case 29: if (!c.seen.empty()) c.seen.erase(*c.seen.begin()); break;
        case 30: string_of(c.by_id[token()]) = text(1 + below(4)); break;
        case 31: if (!c.by_id.empty()) c.by_id.erase(Token{c.by_id.begin()->first}); break;
        case 32: c.motd = text(below(12)); break;
        default: c.tick = token();
    }
}

// The same through proxies: alone, or in a transaction.
template<class Ref>
void change_by_proxy(Ref c) {
    auto units = c.units();
    const std::size_t n = units.size();
    switch (below(14)) {
        case 0: case 1: units.emplace_back().name() = text(1 + below(5)); break;
        case 2: if (n) units.pop_back(); break;
        case 3: if (n) units.erase(below(n)); break;
        case 4: if (n) units[below(n)].name() = text(below(7)); break;
        case 5: if (n) units[below(n)].items().push_back(token()); break;
        case 6: if (n) units[below(n)].items().clear(); break;
        case 7: if (n) units[below(n)].title().emplace() = text(1 + below(4)); break;
        case 8: if (n) units[below(n)].title().reset(); break;
        case 9: if (n) units[below(n)].last().template emplace<visible::Buff>(token()); break;
        case 10: string_ref(c.names()[token()]) = text(1 + below(4)); break;
        case 11: c.scores()[token()] = token(); break;
        case 12: c.motd() = text(below(12)); break;
        default: c.tick() = token();
    }
}

template<class T>
void random_round(XBuffer<T>& b) {
    if (below(25) == 0) (void)b.reset();
    check(b.edit([](T& w) { for (int i = 0; i < 8; ++i) change(w.content); }), "edit");
    if (below(3) == 0) for (int i = 0; i < 4; ++i) change_by_proxy(b.root().content());
    if (below(3) == 0) {
        const bool commit = below(2) == 0;
        const XStatus done = b.transact([&](auto w) {
            for (int i = 0; i < 4; ++i) change_by_proxy(w.content());
            return commit;
        });
        check(done.has_value() == commit, "transact");
    }
    if (below(40) == 0) check(b.relayout().has_value(), "relayout");
    if (below(40) == 0) b = b.clone();
    if (!b.ok()) {
        check(false, b.error_message());
        b.clear_error();
    }
}

using Buffer = XBuffer<visible::World>;
std::string out;
std::vector<char> room(maximum);

void send_compact(Buffer& b, const Held& held) {
    b.save_compact_into(out);
    check(!out.empty(), "save_compact wrote nothing");
    clean(out, held, "save_compact");
    const std::size_t n = b.save_compact_into(std::span<char>(room));
    clean({room.data(), n}, held, "save_compact into a span");
    out.assign(8, '\0');
    (void)b.save_compact_at(out, 8);
    clean(out, held, "save_compact_at");
}

// `b` with the motd of `other` in place of its own.
void send_composed(Buffer& b, Buffer& other) {
    Content& c = b.plain_root().content;
    const XString& motd = other.plain_root().content.motd;
    b.save_compact_into(out, {}, xassign(c.motd, motd));
    Held held(c);
    for (std::size_t i = 0; i + 8 <= c.motd.size(); ++i) held.tokens.erase(load(c.motd.data() + i));
    held.add(motd);
    clean(out, held, "save_compact with xassign");
}

#if XBUFFER_SCRUB
void send_image(Buffer& b, const Held& held, XDeltaBaseline& link, XDeltaBaseline& span_link) {
    b.save_verified_into(out);
    check(!out.empty(), "save_verified wrote nothing");
    clean(out, held, "save_verified");
    if (below(4) == 0) {   // a server that receives the object and sends it on
        XReceiver<XLink::server_peer> rx{maximum_capacity(maximum)};
        auto relay = Buffer::create(256, maximum_capacity(maximum));
        check(rx.reload(relay, out).has_value(), "reload");
        check(relay.edit([](visible::World& w) { change(w.content); }), "relay edit");
        std::string wire = relay.save_verified();
        clean(wire, Held(relay.plain_root().content), "save_verified of a received object");
    }
    {
        const XBorrowedWire wire = b.borrow_wire(out);
        clean({reinterpret_cast<const char*>(wire.data()), wire.size()}, held, "borrow_wire");
    }
    b.save_delta_into(out, link);
    clean(out, held, "save_delta");
    const std::size_t n = b.save_delta_into(std::span<char>(room), span_link);
    clean({room.data(), n}, held, "save_delta into a span");
}

// Blocks retired in a scope are still in the image a save inside it writes.
void send_in_scope(Buffer& b) {
    if constexpr (!detail::pin_quarantine) {   // refused there
        check(b.edit([&](visible::World& w) {
            for (int i = 0; i < 4; ++i) change(w.content);
            check(b.try_save_verified_into(out).has_value(), "try_save_verified_into in edit()");
            clean(out, Held(w.content), "save_verified in edit()");
            for (int i = 0; i < 4; ++i) change(w.content);
            check(b.try_save_compact_into(out).has_value(), "try_save_compact_into in edit()");
            clean(out, Held(w.content), "save_compact in edit()");
        }), "edit with sends");
    }
}
#endif

void random_objects(int objects) {
    for (int o = 0; o < objects; ++o) {
        auto b = Buffer::create(256, maximum_capacity(maximum));
        auto other = Buffer::create(256, maximum_capacity(maximum));
#if XBUFFER_SCRUB
        XDeltaBaseline link, span_link;
#endif
        for (int round = 0; round < 40; ++round) {
            random_round(b);
            const Held held(b.plain_root().content);
            send_compact(b, held);
            if (below(8) == 0) {
                random_round(other);
                send_composed(b, other);
            }
#if XBUFFER_SCRUB
            send_image(b, held, link, span_link);
            if (below(8) == 0) send_in_scope(b);
#endif
        }
    }
}

// The control: without the switches the image of the unmarked type holds old
// tokens and the search finds them; one relayout() leaves none (a save made
// before the program was built with the switch, DEPLOYMENT.md section 4.1).
void unmarked_objects() {
    std::size_t before = 0;
    for (int o = 0; o < 10; ++o) {
        auto b = XBuffer<visible::Internal>::create(256, maximum_capacity(maximum));
        for (int round = 0; round < 20; ++round) random_round(b);
        const Held held(b.plain_root().content);
        before += old_tokens(b.save_verified(), held);
        check(b.relayout().has_value(), "relayout of the unmarked type");
        clean(b.save_verified(), held, "save_verified after relayout()");
    }
    check(scrubbed ? before == 0 : before != 0, "old values in the images of the unmarked type");
}

void receive_only() {
    XReceiver<XLink::from_server> rx{maximum_capacity(maximum)};
    auto view = XBuffer<visible::Received>::create(256, maximum_capacity(maximum));
    check(view.edit([](visible::Received& v) { v.scores[1] = 2; }), "a client's own change");
    check(!rx.reload(view, out).has_value(), "a wire of another type");
}
} // namespace

int main(int argc, char** argv) {
    random_objects(argc > 1 ? std::atoi(argv[1]) : 400);
    unmarked_objects();
    receive_only();
    if (failures) {
        std::fprintf(stderr, "test_client_visible: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("test_client_visible: PASS (%s)\n", scrubbed ? "XBUFFER_SCRUB=1" : "save_compact only");
    return 0;
}
