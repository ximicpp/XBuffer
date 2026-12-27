// Type evolution: a later version of a record takes new fields from the XSpare of the version before. Both versions have
// one fingerprint and read each other's messages; there is no conversion step.
// docs/rewrite/API.md, "Evolution", has the rules that the compiler checks.
#pragma once

#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace xbuffer::image {

// The rules between two versions, in the order in which they are checked.
enum class EvolutionRule : std::uint8_t {
    kept,        // a field of the old version has its name, its place and its type
    from_spare,  // all else in the new version lies in an XSpare of the old one
    plain,       // and has no containers
    no_padding,  // no byte of an old XSpare is padding now
    all_hold,
};
struct BrokenRule {
    EvolutionRule rule;
    std::string_view field;  // of the new version, or for `kept` of the old one
};

// The index of the field with this name that is not XSpare, or the number of fields.
constexpr std::uint32_t find_field(const Type& record, std::string_view name) {
    std::uint32_t i = 0;
    while (i != record.count && (record.fields[i].name != name || record.fields[i].type->kind == Kind::spare)) {
        ++i;
    }
    return i;
}

// All that `old` has stands in `now` at the same place. A record inside may be a later version, with more fields. This is
// more than equal fingerprints: two versions that took different fields from one XSpare have the same.
constexpr bool keeps_fields(const Type& now, const Type& old);
constexpr bool keeps_type(const Type& now, const Type& old) {
    return now.kind == old.kind && now.size == old.size && (old.kind != Kind::array || now.count == old.count) &&
           (old.kind != Kind::record || keeps_fields(now, old)) &&
           (!old.has_element() || keeps_type(*now.element, *old.element)) &&
           (!old.has_value() || keeps_type(*now.value, *old.value));
}
constexpr bool keeps_field(const Type& now, const Field& old) {
    const std::uint32_t i = find_field(now, old.name);
    return i != now.count && now.fields[i].offset == old.offset && keeps_type(*now.fields[i].type, *old.type);
}
constexpr bool keeps_fields(const Type& now, const Type& old) {
    for (std::uint32_t i = 0; i != old.count; ++i) {
        if (old.fields[i].type->kind != Kind::spare && !keeps_field(now, old.fields[i])) {
            return false;
        }
    }
    return true;
}
constexpr bool same_in_fingerprint(const Type& now, const Type& old) {
    Fingerprint a;
    Fingerprint b;
    a.element(now);
    b.element(old);
    return a.hash == b.hash;
}

// How many bytes from `begin` to `end` are in an XSpare of the record.
constexpr std::uint32_t spare_bytes(const Type& record, std::uint32_t begin, std::uint32_t end) {
    std::uint32_t bytes = 0;
    for (std::uint32_t i = 0; i != record.count; ++i) {
        const Field& field = record.fields[i];
        if (field.type->kind == Kind::spare) {
            const std::uint32_t from = field.offset > begin ? field.offset : begin;
            const std::uint32_t to = field.offset + field.type->size < end ? field.offset + field.type->size : end;
            bytes += from < to ? to - from : 0;
        }
    }
    return bytes;
}

constexpr BrokenRule check_evolution(const Type& now, const Type& old) {
    for (std::uint32_t i = 0; i != old.count; ++i) {
        const Field& field = old.fields[i];
        if (field.type->kind != Kind::spare &&
            !(keeps_field(now, field) && same_in_fingerprint(*now.fields[find_field(now, field.name)].type, *field.type))) {
            return {EvolutionRule::kept, field.name};
        }
    }
    for (std::uint32_t i = 0; i != now.count; ++i) {
        const Field& field = now.fields[i];
        const std::uint32_t end = field.offset + field.type->size;
        const bool added = field.type->kind == Kind::spare || find_field(old, field.name) == old.count;
        if (added && spare_bytes(old, field.offset, end) != field.type->size) {
            return {EvolutionRule::from_spare, field.name};
        }
        if (added && !all_of(*field.type, Kind::record, [](const Type& type, Kind) {
                return type.kind != Kind::string && type.kind != Kind::vector && type.kind != Kind::map;
            })) {
            return {EvolutionRule::plain, field.name};
        }
        const bool padded = added && !all_of(*field.type, Kind::record, [](const Type& type, Kind) {
            return type.kind != Kind::record || padded_field(type) == type.count;
        });
        if (padded || spare_bytes(old, end, i + 1 != now.count ? now.fields[i + 1].offset : now.size) != 0) {
            return {EvolutionRule::no_padding, field.name};
        }
    }
    return {EvolutionRule::all_hold, {}};
}

// Instantiated for the first field that breaks a rule.
template <class NEW, EvolutionRule BROKEN, Text FIELD>
consteval void refuse_evolution() {
    static_assert(BROKEN != EvolutionRule::kept,
                  "XBUFFER_EVOLVES: this FIELD of the old version is not in NEW, or it has another place or another type; if a "
                  "record in it is a later version, that record has its own XBUFFER_EVOLVES line above");
    static_assert(BROKEN != EvolutionRule::from_spare,
                  "XBUFFER_EVOLVES: this FIELD of NEW is not in the old version, and does not lie in an XSpare of it");
    static_assert(BROKEN != EvolutionRule::plain,
                  "XBUFFER_EVOLVES: this new FIELD has a container; what was an XSpare holds only numbers, enums, "
                  "XOptional, std::array and records of them");
    static_assert(BROKEN != EvolutionRule::no_padding,
                  "XBUFFER_EVOLVES: in or behind this FIELD of NEW there is padding where the old version has an XSpare; "
                  "fill it with an XSpare");
}
template <class NEW, class OLD>
consteval bool evolves() {
    constexpr BrokenRule broken = check_evolution(Described<NEW>::type, Described<OLD>::type);
    if constexpr (broken.rule != EvolutionRule::all_hold) {
        constexpr std::string_view field = broken.field;
        refuse_evolution<NEW, broken.rule, Text<field.size()>(field)>();
    }
    return true;
}

}  // namespace xbuffer::image

// NEW is the version after OLD. Above this line are the XBUFFER_RECORD lines of both, and the XBUFFER_EVOLVES lines of OLD and
// of the records in NEW, if they have any. Every version names only the one before it. In NEW a field that OLD does not have
// reads as 0 when the message comes from an old program.
#define XBUFFER_EVOLVES(NEW, OLD)                                                                      \
    static_assert(!std::is_same_v<NEW, OLD>, "XBUFFER_EVOLVES: the new version is a type of its own"); \
    static_assert(sizeof(NEW) == sizeof(OLD) && alignof(NEW) == alignof(OLD),                          \
                  "XBUFFER_EVOLVES: the new version has the size and alignment of the old one");       \
    template <>                                                                                        \
    inline constexpr std::type_identity<OLD> xbuffer::image::EVOLVES_FROM<NEW>{};                      \
    static_assert(xbuffer::image::evolves<NEW, OLD>());
