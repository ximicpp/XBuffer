// A message for the tests of the native library: as a C++ type, and described by hand as the generated C# code does it. And what
// C# does without a call of the library.
#pragma once

#include "xbuffer_core.h"

#include <xbuffer/image.hpp>
#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

inline void require(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        std::exit(1);
    }
}

using xbuffer::image::Kind;
inline const XType* type_of(Kind kind, std::uint32_t size, std::uint32_t align, const XType* element = nullptr,
                     const XType* value = nullptr) {
    const XDescription description{static_cast<std::uint32_t>(kind), size, align, 0, element, value, nullptr, nullptr, nullptr};
    return xc_type(&description);
}
inline XField field(std::string_view name, std::size_t offset, const XType* type) {
    return {name.data(), static_cast<std::uint32_t>(name.size()), static_cast<std::uint32_t>(offset), type};
}
template <class T>
const XType* record_of(const std::vector<XField>& fields, const void* start) {
    const XDescription description{static_cast<std::uint32_t>(Kind::record), sizeof(T), alignof(T),
                                   static_cast<std::uint32_t>(fields.size()), nullptr, nullptr, fields.data(), nullptr, start};
    return xc_type(&description);
}

inline const XType* const NUMBER = type_of(Kind::signed_int, 4, 4);
inline const XType* const TEXT = type_of(Kind::string, 12, 4);
inline const XType* const UNIT = [] {
    std::byte start[sizeof(Unit)]{};
    const std::int32_t hp = 100;
    std::memcpy(start + offsetof(Unit, hp), &hp, sizeof hp);
    return record_of<Unit>({field("id", offsetof(Unit, id), type_of(Kind::unsigned_int, 4, 4)),
                            field("hp", offsetof(Unit, hp), NUMBER), field("name", offsetof(Unit, name), TEXT),
                            field("armor", offsetof(Unit, armor), type_of(Kind::optional, 8, 4, NUMBER))},
                           start);
}();
inline const XType* const UNITS = type_of(Kind::vector, 12, 4, UNIT);
inline const XType* const NAMED = type_of(Kind::map, 12, 4, TEXT, UNIT);
inline const XType* const NUMBERS = type_of(Kind::vector, 12, 4, NUMBER);

inline const XMessage* describe() {
    const XType* const world = record_of<World>(
        {field("tick", offsetof(World, tick), type_of(Kind::unsigned_int, 8, 8)), field("units", offsetof(World, units), UNITS),
         field("named", offsetof(World, named), NAMED), field("scores", offsetof(World, scores), NUMBERS)},
        nullptr);
    std::uint64_t fingerprint = 0;
    const XMessage* const message = xc_message("test.World", 10, world, 0, &fingerprint);
    require(fingerprint == xbuffer::image::fingerprint_of(xbuffer::image::message_of<World>()), "the fingerprint");
    return message;
}

inline constexpr std::string_view LONG = "text that takes a block of its own";
inline void set(XCtl* c, void* unit, std::uint32_t id, std::string_view name) {
    std::memcpy(unit, &id, sizeof id);
    xc_set_text(c, static_cast<std::byte*>(unit) + offsetof(Unit, name), name.data(), static_cast<std::uint32_t>(name.size()));
}
inline void set(Unit& unit, std::uint32_t id, std::string_view name) {
    unit.id = id;
    unit.name = name;
}

// What C# does in an edit that begins while `quiet` is 1.
inline void begin_quietly(XCtl* c) {
    require(c->quiet == 1 && c->writing == 0, "an edit without a call");
    c->untold = 1;
    c->writing = ++c->version;
}
inline std::uint32_t end(XCtl* c) {
    if (c->untold == 0) {
        return xc_end(c);
    }
    c->version = c->writing + 1;
    c->writing = 0;
    return 0;
}
inline World& world_of(XCtl* c) { return *reinterpret_cast<World*>(c->root); }
