// The C interface of the native library as a program without .NET sees it: it describes a type by hand, makes the same changes
// through xbuffer_core.h and with XBuffer<T>, and both send the same bytes. What each change does is the business of
// tests/public/test_untyped.cpp; this one runs on every platform that a package has a library for.
#include "xbuffer_core.h"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

struct Unit {
    std::uint32_t id;
    std::int32_t hp = 100;
    xbuffer::XString name;
    xbuffer::XOptional<std::int32_t> armor;
};
struct World {
    std::uint64_t tick;
    xbuffer::XVector<Unit> units;
    xbuffer::XMap<xbuffer::XString, Unit> named;
    xbuffer::XVector<std::int32_t> scores;
};
XBUFFER_RECORD(Unit, id, hp, name, armor)
XBUFFER_RECORD(World, tick, units, named, scores)
XBUFFER_MESSAGE(World, "test.World")

namespace {

void require(bool ok, const char* what) {
    if (!ok) {
        std::printf("test_native_core: FAILED: %s\n", what);
        std::exit(1);
    }
}

using xbuffer::image::Kind;
const XType* type_of(Kind kind, std::uint32_t size, std::uint32_t align, const XType* element = nullptr,
                     const XType* value = nullptr) {
    const XDescription description{static_cast<std::uint32_t>(kind), size, align, 0, element, value, nullptr, nullptr, nullptr};
    return xc_type(&description);
}
XField field(std::string_view name, std::size_t offset, const XType* type) {
    return {name.data(), static_cast<std::uint32_t>(name.size()), static_cast<std::uint32_t>(offset), type};
}
template <class T>
const XType* record_of(const std::vector<XField>& fields, const void* start) {
    const XDescription description{static_cast<std::uint32_t>(Kind::record), sizeof(T), alignof(T),
                                   static_cast<std::uint32_t>(fields.size()), nullptr, nullptr, fields.data(), nullptr, start};
    return xc_type(&description);
}

const XType* const NUMBER = type_of(Kind::signed_int, 4, 4);
const XType* const TEXT = type_of(Kind::string, 12, 4);
const XType* const UNIT = [] {
    std::byte start[sizeof(Unit)]{};
    const std::int32_t hp = 100;
    std::memcpy(start + offsetof(Unit, hp), &hp, sizeof hp);
    return record_of<Unit>({field("id", offsetof(Unit, id), type_of(Kind::unsigned_int, 4, 4)),
                            field("hp", offsetof(Unit, hp), NUMBER), field("name", offsetof(Unit, name), TEXT),
                            field("armor", offsetof(Unit, armor), type_of(Kind::optional, 8, 4, NUMBER))},
                           start);
}();
const XType* const UNITS = type_of(Kind::vector, 12, 4, UNIT);
const XType* const NAMED = type_of(Kind::map, 12, 4, TEXT, UNIT);
const XType* const NUMBERS = type_of(Kind::vector, 12, 4, NUMBER);

const XMessage* describe() {
    const XType* const world = record_of<World>(
        {field("tick", offsetof(World, tick), type_of(Kind::unsigned_int, 8, 8)), field("units", offsetof(World, units), UNITS),
         field("named", offsetof(World, named), NAMED), field("scores", offsetof(World, scores), NUMBERS)},
        nullptr);
    std::uint64_t fingerprint = 0;
    const XMessage* const message = xc_message("test.World", 10, world, 0, &fingerprint);
    require(fingerprint == xbuffer::image::fingerprint_of(xbuffer::image::message_of<World>()), "the fingerprint");
    return message;
}

constexpr std::string_view LONG = "text that takes a block of its own";
void set(XCtl* c, void* unit, std::uint32_t id, std::string_view name) {
    std::memcpy(unit, &id, sizeof id);
    xc_set_text(c, static_cast<std::byte*>(unit) + offsetof(Unit, name), name.data(), static_cast<std::uint32_t>(name.size()));
}
void set(Unit& unit, std::uint32_t id, std::string_view name) {
    unit.id = id;
    unit.name = name;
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
