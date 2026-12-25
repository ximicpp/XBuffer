// Delta sync from a server to a client over a trusted link
// (docs/DELTA_SYNC.md). The server mutates its buffer in place and keeps one
// XDeltaBaseline per client (or per group of clients that always get the
// same deltas); each tick it sends only the bytes that changed. The client
// applies them with XReceiver<XLink::from_server>, which checks the delta's
// framing (admit) and patches its copy in place.
//
// A delta that does not follow what the client holds (one was lost, the
// client restarted) is rejected; the client then asks for a key delta and the
// server resets that client's baseline. Deltas need the same schema on both
// ends: when the schema handshake (examples/schema_handshake.cpp) does not
// answer `same` for the root type, send whole wires instead
// (docs/SCHEMA_EVOLUTION.md).
//
// A server that edits the same buffer for a long time leaves holes and spare
// capacity behind; between ticks it relayouts the buffer when
// relayout_advised() says so (docs/USER_GUIDE.md section 4.4). Only the
// sender does that, never the client's copy.
//
// The client refreshes only what changed: XDeltaChanges (experimental) reads
// it from the delta (docs/DELTA_SYNC.md section 8).
//
// View is marked XBUFFER_CLIENT_VISIBLE, so save_delta compiles only with
// XBUFFER_SCRUB=1 (examples/CMakeLists.txt): a delta copies changed bytes, and
// without the switch some of them are data the server removed
// (docs/DEPLOYMENT.md section 4.1).
#include "../contrib/delta/xbuffer_delta.hpp"
#include "../experimental/xbuffer_delta_changes.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    XString name;
};
XBUFFER_RECORD(Unit, id, hp, name)

struct View {
    std::uint64_t tick;
    XVector<Unit> units;
    XSpare<4> spare{};  // no padding in a type a client receives
};
XBUFFER_RECORD(View, tick, units, spare)
XBUFFER_REGISTER_SCHEMA_NAME(View, "example.View")
XBUFFER_CLIENT_VISIBLE(View)

int main() {
    // Server: the world as this client sees it.
    // world.root() is a proxy (XRef<View>): v.units().emplace_back() may grow
    // the buffer, and the proxies stay valid. Each field has an accessor.
    auto world = XBuffer<View>::create();
    auto units = world.root().units();
    for (std::uint32_t i = 0; i < 8; ++i) {
        auto u = units.emplace_back();
        u.id() = i;
        u.hp() = 100;
        u.name() = "unit-" + std::to_string(i);
    }
    XDeltaBaseline client_base;  // what the client holds: nothing yet

    // Client: its copy, the cursor that says which state the copy holds, and
    // the receiver for data from the server.
    auto held = XBuffer<View>::create(4096, maximum_capacity(1 << 20));
    XDeltaCursor cursor;
    XReceiver<XLink::from_server> rx(maximum_capacity(1 << 20));

    // What the client shows on screen follows each delta it applied.
    XDeltaChanges changes;
    const auto refresh = [&](const std::string& applied) {
        (void)changes.read(held, applied, cursor);  // false: everything() is true, and each() names all
        held.read([&](const View& v) {
            std::printf("  refresh %s:", changes.everything() ? "everything" : "units");
            changes.each(v.units, [&](std::size_t i) { std::printf(" %s (hp %d)", v.units[i].name.c_str(), v.units[i].hp); });
            std::printf("\n");
        });
    };

    std::string delta;
    for (int tick = 1; tick <= 6; ++tick) {
        // Server, between ticks: shed what earlier edits left behind once it
        // pays. Proxies such as `units` stay valid; the next delta to each
        // client is larger once.
        if (world.relayout_advised()) (void)world.relayout();

        // Server: change a few fields in place, then write the delta. A pin
        // scope gives plain references at plain speed; the buffer does not
        // move while it runs.
        if (!world.edit([&](View& v) {
            v.tick = std::uint64_t(tick);
            v.units[std::size_t(tick)].hp -= 7 * tick;
            if (tick == 3) {
                Unit& u = v.units.emplace_back();
                u.id = 8;
                u.hp = 50;
                u.name = "reinforcement";
            }
        })) {
            std::printf("tick %d: %s\n", tick, world.error_message());
            world.clear_error();  // the change is left out; the world goes on
        }
        const XDeltaStats stats = save_delta_into(world, delta, client_base);
        if (stats.empty) continue;  // nothing changed: nothing to send
        if (tick == 4) {
            std::printf("tick %d: delta of %zu bytes lost on the way\n", tick, delta.size());
            continue;
        }

        // Client: apply; on rejection ask for a key delta.
        const XStatus r = apply_delta(rx, held, delta, cursor);
        if (!r) {
            std::printf("tick %d: delta rejected (%s); asking for a key delta\n", tick, r.error().message.c_str());
            client_base.reset();  // server: the next delta for this client is a key delta
            save_delta_into(world, delta, client_base);
            if (!apply_delta(rx, held, delta, cursor)) return 1;
            std::printf("tick %d: key delta of %zu bytes applied\n", tick, delta.size());
            refresh(delta);
            continue;
        }
        std::printf("tick %d: %s delta of %zu bytes applied (whole buffer %zu bytes)\n", tick,
                    stats.key ? "key" : "small", delta.size(), world.save_compact().size());
        refresh(delta);
    }

    // The client's copy is the server's, read in place.
    const auto v = world.root();
    const bool same = held.read([&](const View& seen) {
        const bool equal = seen.tick == v.tick() && seen.units.size() == v.units().size() &&
                           seen.units[5].hp == v.units()[5].hp();
        std::printf("client holds tick %llu, %zu units, unit 5 hp %d: %s\n",
                    static_cast<unsigned long long>(seen.tick), std::size_t(seen.units.size()), seen.units[5].hp,
                    equal ? "same as the server" : "DIFFERENT");
        return equal;
    });
    return same ? 0 : 1;
}
