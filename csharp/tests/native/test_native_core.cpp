// The C interface of the native library as a program without .NET sees it: it describes a type by hand, makes the same changes
// through xbuffer_core.h and with XBuffer<T>, and both send the same bytes. What each change does is the business of
// tests/public/test_untyped.cpp; this one runs on every platform that a package has a library for.
#include "world.hpp"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace {

// Edits that only write values, of which the core hears with the next call; `a` and `b` have the same content.
void quiet_edits(XCtl* a, XCtl* b) {
    const auto pack_of = [](XCtl* c) {
        std::uint32_t bytes = 0;
        const void* const packed = xc_pack(c, &bytes);
        return std::string(static_cast<const char*>(packed), bytes);
    };
    const auto code = [](xbuffer::XErrc error) { return static_cast<std::uint32_t>(error); };
    const std::string before = pack_of(a);
    require(pack_of(b) == before, "two buffers with the same content");

    // A sender notices them, and a receiver whose buffer has changed refuses the next frame.
    XSender* const sender = xc_new_sender();
    XFrame frame{};
    XStream stream{};
    require(xc_next(sender, a, &frame) == 0 && xc_apply(b, &stream, frame.start, frame.bytes, 1 << 20) == 0, "a whole frame");
    for (const std::uint64_t tick : {11u, 12u, 13u}) {
        begin_quietly(a);
        require(xc_next(sender, a, &frame) == code(xbuffer::XErrc::busy) && a->untold == 0, "xc_next inside an edit");
        world_of(a).tick = tick;
        require(end(a) == 0, "an edit that the core has heard of");
        begin_quietly(a);
        world_of(a).units[0].hp = static_cast<std::int32_t>(tick);
        require(end(a) == 0 && a->untold == 1, "an edit that the core has not heard of");
        std::uint32_t bytes = 0;
        require(a->sendable != 0 && xc_borrow(a, &bytes) == a->root - 32 && bytes == a->sendable, "sendable");
        if (tick == 13) {
            begin_quietly(b);
            end(b);
        }
        require(xc_next(sender, a, &frame) == 0 && frame.empty == 0, "the change of an edit without a call");
        require(xc_apply(b, &stream, frame.start, frame.bytes, 1 << 20) == (tick != 13 ? 0 : code(xbuffer::XErrc::need_whole)),
                "a delta after an edit without a call");
    }
    require(world_of(b).tick == 12 && world_of(b).units[0].hp == 12, "what the deltas brought");
    xc_free_sender(sender);

    // The core hears of the outer edit after the inner one, which ends first.
    for (XCtl* const outer : {a, b}) {
        XCtl* const inner = outer == a ? b : a;
        begin_quietly(outer);
        begin_quietly(inner);
        for (XCtl* const c : {inner, outer, inner}) {
            for (std::uint32_t i = 0; i != 40; ++i) {
                set(c, xc_add(c, UNITS, c->root + offsetof(World, units)), i, LONG);
            }
        }
        require(inner->untold == 0 && end(inner) == 0 && outer->untold == 0, "the inner edit");
        set(outer, xc_add(outer, UNITS, outer->root + offsetof(World, units)), 1, LONG);
        require(end(outer) == 0, "the outer edit");
        xbuffer::XBuffer<World> buffer;
        const std::string packed = pack_of(outer);
        require(bool(xbuffer::XReceiver<xbuffer::XLink::untrusted>(1 << 20).load(buffer, packed)), "the message after both edits");
        require(buffer.read([&](const World& world) {
            return world.units.size() == world_of(outer).units.size() && world.units.back().name == LONG;
        }), "the content after both edits");
    }

    // The limit, and what the buffer gets as a whole.
    begin_quietly(a);
    world_of(a).tick = 1;
    end(a);
    xc_set_limit(a, 100);
    require(a->quiet == 0 && xc_begin(a) == 0 && xc_end(a) == code(xbuffer::XErrc::over_limit), "over the limit");
    xc_set_limit(a, UINT32_MAX);
    require(a->quiet == 1, "within the limit");
    begin_quietly(a);
    require(xc_load(a, before.data(), static_cast<std::uint32_t>(before.size()), 2, 1 << 20) == code(xbuffer::XErrc::busy) &&
                xc_copy(a, b) == code(xbuffer::XErrc::busy) && xc_clear(a) == code(xbuffer::XErrc::busy) && end(a) == 0,
            "a new content inside an edit");
    begin_quietly(a);
    world_of(a).tick = 2;
    end(a);
    require(xc_load(a, before.data(), static_cast<std::uint32_t>(before.size()), 2, 1 << 20) == 0 && pack_of(a) == before,
            "a message after an edit without a call");
    begin_quietly(a);
    world_of(a).tick = 3;
    end(a);
    require(xc_copy(b, a) == 0 && world_of(b).tick == 3 && pack_of(a) == pack_of(b), "a copy after an edit without a call");
}

}  // namespace

int main() {
    require(xc_abi() >> 32 == XC_INTERFACE, "xc_abi");
    static const XMessage* const message = describe();   // for good, as the types: static, so that no tool takes it for a leak
    XCtl* const c = xc_new(message, UINT32_MAX, 1);
    require(c != nullptr, "xc_new");

    require(xc_begin(c) == 0 && c->writing != 0, "xc_begin");
    void* const units = c->root + offsetof(World, units);
    void* const named = c->root + offsetof(World, named);
    for (std::uint32_t i = 0; i != 20; ++i) {
        set(c, xc_add(c, UNITS, units), i, i % 2 != 0 ? LONG : "short");
    }
    xc_erase(c, UNITS, units, 3, 5);
    set(c, xc_insert(c, UNITS, units, 1), 77, LONG);
    XEntry entry;
    xc_entry(NAMED, &entry);
    require(entry.value == 12 && entry.size == 12 + sizeof(Unit) && entry.signpost != 0, "xc_entry");
    set(c, static_cast<std::byte*>(xc_insert_entry(c, NAMED, named, 0, "b", 1)) + entry.value, 1, "x");
    set(c, static_cast<std::byte*>(xc_insert_entry(c, NAMED, named, 0, "a", 1)) + entry.value, 2, LONG);
    const std::int32_t scores[]{1, 2, 3};
    xc_append(c, NUMBERS, c->root + offsetof(World, scores), scores, 3);
    require(xc_end(c) == 0 && c->writing == 0, "xc_end");

    xbuffer::XBuffer<World> buffer;
    require(bool(buffer.edit([&](World& world) {
        for (std::uint32_t i = 0; i != 20; ++i) {
            set(world.units.emplace_back(), i, i % 2 != 0 ? LONG : "short");
        }
        world.units.erase(world.units.begin() + 3, world.units.begin() + 8);
        set(*world.units.emplace(world.units.begin() + 1), 77, LONG);
        set(world.named["b"], 1, "x");
        set(world.named["a"], 2, LONG);
        world.scores.append(scores);
    })), "edit");

    std::uint32_t bytes = 0;
    const void* const packed = xc_pack(c, &bytes);
    const std::string sent(static_cast<const char*>(packed), bytes);
    std::string expected;
    require(bool(buffer.pack(expected)) && sent == expected, "xc_pack writes the bytes of pack()");

    // Back again, on both kinds of links and in place.
    XCtl* const other = xc_new(message, 100, 0);
    for (const std::uint32_t care : {0u, 1u, 2u}) {
        require(xc_load(other, sent.data(), bytes, care, 1 << 20) == 0, "xc_load");
        std::uint32_t size = 0;
        require(xc_borrow(other, &size) != nullptr && size == bytes, "xc_borrow");
        const void* const again = xc_pack(other, &size);
        require(std::string_view(static_cast<const char*>(again), size) == sent, "what xc_load has loaded");
    }
    void* room = nullptr;
    require(xc_prepare(other, bytes, 1 << 20, &room) == 0 && room != nullptr, "xc_prepare");
    std::memcpy(room, sent.data(), bytes);
    require(xc_commit(other, other, bytes, 2) == 0 && xc_size(other) == bytes, "xc_commit");
    require(xc_load(other, sent.data(), bytes - 8, 2, 1 << 20) == static_cast<std::uint32_t>(xbuffer::XErrc::damaged), "a part");
    require(xc_load(other, sent.data(), bytes, 2, bytes - 1) == static_cast<std::uint32_t>(xbuffer::XErrc::over_limit), "a limit");

    // Deltas both ways.
    XSender* const sender = xc_new_sender();
    XFrame frame{};
    require(sender != nullptr && xc_next(sender, c, &frame) == 0 && frame.whole == 1, "xc_next");
    xbuffer::XBuffer<World> follower;
    xbuffer::XDeltaReceiver<World> receiver;
    require(bool(receiver.apply(follower, {static_cast<const std::byte*>(frame.start), frame.bytes}, 1 << 20)), "a delta of C#");
    require(xc_next(sender, c, &frame) == 0 && frame.empty == 1 && frame.whole == 0, "nothing new");
    std::string again;
    require(bool(follower.pack(again)) && again == sent, "what the delta brought to C++");
    xbuffer::XDeltaSender<World> peer;
    XStream stream{};
    for (const std::uint64_t tick : {5, 6}) {
        require(bool(buffer.edit([&](World& world) { world.tick = tick; })) && bool(peer.next(buffer, again)), "next");
        require(xc_apply(other, &stream, again.data(), static_cast<std::uint32_t>(again.size()), 1 << 20) == 0, "xc_apply");
        require(reinterpret_cast<const World*>(other->root)->tick == tick, "what the delta brought to C#");
    }
    require(xc_apply(other, &stream, again.data(), static_cast<std::uint32_t>(again.size()), 1 << 20) ==
                static_cast<std::uint32_t>(xbuffer::XErrc::need_whole),
            "a frame twice");
    xc_restart(sender);
    require(xc_whole(sender, &frame) == static_cast<std::uint32_t>(xbuffer::XErrc::need_whole), "xc_whole after xc_restart");
    xc_free_sender(sender);

    require(c->quiet == 0, "the places that a change ends are only known to the core");
    XCtl* const same = xc_new(message, UINT32_MAX, 0);
    require(xc_load(same, sent.data(), bytes, 2, 1 << 20) == 0 && xc_load(other, sent.data(), bytes, 0, 1 << 20) == 0, "xc_load");
    require(other->quiet == 0, "larger than its limit");
    xc_set_limit(other, UINT32_MAX);
    quiet_edits(same, other);
    xc_free(same);

    char hello[256];
    std::uint32_t size = sizeof hello;
    std::uint8_t different = 1;
    require(xc_hello(&message, 1, hello, &size) == 0 && std::string_view(hello, size) == xbuffer::handshake_hello<World>(), "xc_hello");
    require(xc_check_hello(&message, 1, hello, size, &different) == 0 && different == 0, "xc_check_hello");

    xc_free(other);
    xc_free(c);
    std::printf("test_native_core: passed\n");
    return 0;
}
