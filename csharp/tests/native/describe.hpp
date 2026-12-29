// The types of C++ described through the C interface, as a program in another language does it. For the tests.
#pragma once

#include "xbuffer_core.h"

#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

// Each type once, its parts first. Describing a type again would not be wrong, only slow.
inline const XType* describe(const xbuffer::image::Type& type) {
    static std::map<const xbuffer::image::Type*, const XType*> described;
    const auto known = described.find(&type);
    if (known != described.end()) {
        return known->second;
    }
    std::vector<XField> fields;
    XDescription description{static_cast<std::uint32_t>(type.kind), type.size, type.align, type.count, nullptr, nullptr, nullptr, nullptr, nullptr};
    if (type.has_element()) {
        description.element = describe(*type.element);
    }
    if (type.has_value()) {
        description.value = describe(*type.value);
    }
    if (type.kind == xbuffer::image::Kind::record) {
        for (std::uint32_t i = 0; i != type.count; ++i) {
            const xbuffer::image::Field& field = type.fields[i];
            fields.push_back({field.name.data(), static_cast<std::uint32_t>(field.name.size()), field.offset, describe(*field.type)});
        }
        description.fields = fields.data();
        description.start = type.start;
    }
    return described[&type] = xc_type(&description);
}

template <class T>
const XType* describe() {
    return describe(xbuffer::image::type_of<T>());
}

template <class T>
const XMessage* describe_message(std::uint64_t& fingerprint) {
    const xbuffer::image::Message& message = xbuffer::image::message_of<T>();
    return xc_message(message.name.data(), static_cast<std::uint32_t>(message.name.size()), describe(*message.type),
                      message.to_players, &fingerprint);
}
