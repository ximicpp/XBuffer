// The handshake: when a connection opens, both ends exchange the names and fingerprints of their messages and learn which
// ones they cannot exchange. Without it the first such message is refused with wrong_type.
// docs/rewrite/API.md, "Handshake".
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/type.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xbuffer {

namespace image {

struct Greeting {
    std::string_view name;
    std::uint64_t type;
    std::span<const std::uint64_t> added;  // ascending: a hash for each field that a later version of a record added
};

// Calls found(hash) for each field in the type that XBUFFER_EVOLVES brought in. The fingerprint does not contain them, so it
// is also that of a version which took other fields from the same XSpare. `path` has the fields around this type; like the
// fingerprint it knows names, offsets, kinds and sizes, but no C++ names.
template <class Found>
constexpr void each_added_field(const Type& type, Fingerprint path, Found& found) {
    if (type.kind != Kind::record) {
        if (type.has_element()) {
            each_added_field(*type.element, path, found);
        }
        if (type.has_value()) {
            path.number(0, 1);   // a map can have the same field in its keys and in its values
            each_added_field(*type.value, path, found);
        }
        return;
    }
    const Type* first = &type;
    while (first->evolves) {
        first = first->evolves_from;
    }
    for (std::uint32_t i = 0; i != type.count; ++i) {
        const Field& field = type.fields[i];
        if (field.type->kind == Kind::spare) {
            continue;
        }
        Fingerprint here = path;
        here.name(field.name);
        here.number(static_cast<std::uint32_t>(field.type->kind), 1);
        here.number(field.offset, 4);
        here.number(field.type->size, 4);
        bool added = true;
        for (std::uint32_t k = 0; k != first->count; ++k) {
            added = added && (first->fields[k].name != field.name || first->fields[k].type->kind == Kind::spare);
        }
        if (added) {
            Fingerprint whole = here;
            whole.detail(*field.type);
            found(whole.hash);
        }
        each_added_field(*field.type, here, found);
    }
}
template <class T>
struct AddedFields {
    static constexpr std::size_t count = [] {
        std::size_t result = 0;
        auto found = [&](std::uint64_t) { ++result; };
        each_added_field(type_of<T>(), {}, found);
        return result;
    }();
    static constexpr std::array<std::uint64_t, count> value = [] {
        std::array<std::uint64_t, count> result{};
        std::size_t next = 0;
        auto found = [&](std::uint64_t hash) { result[next++] = hash; };
        each_added_field(type_of<T>(), {}, found);
        std::sort(result.begin(), result.end());
        return result;
    }();
};
template <class... Ts>
inline constexpr std::array<Greeting, sizeof...(Ts)> GREETINGS{
    Greeting{message_of<Ts>().name, fingerprint<Ts>(), AddedFields<Ts>::value}...};

// A hello: these four bytes, the number of messages as u32, and for each of them the length of its name as u8, the name, the
// fingerprint, the number of added fields as u32 and their hashes, ascending. All integers have their lowest byte first.
inline constexpr std::array<std::uint8_t, 4> HELLO_MARK{'X', 'H', 1, FORMAT_VERSION};  // 1: the version of the hello

std::string write_hello(std::span<const Greeting> messages);
XStatus read_hello(std::span<const Greeting> messages, XBytes hello, std::vector<std::string_view>* different);

// ---------------------------------------------------------------- the bytes

inline void add_number(std::string& out, std::uint64_t value, int bytes) {
    for (int i = 0; i != bytes; ++i) {
        out += static_cast<char>(value >> 8 * i & 0xff);
    }
}
inline std::uint64_t number_at(const std::byte* from, std::size_t bytes) noexcept {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i != bytes; ++i) {
        value |= std::to_integer<std::uint64_t>(from[i]) << 8 * i;
    }
    return value;
}

inline std::string write_hello(std::span<const Greeting> messages) {
    std::string hello(HELLO_MARK.begin(), HELLO_MARK.end());
    add_number(hello, messages.size(), 4);
    for (const Greeting& message : messages) {
        add_number(hello, message.name.size(), 1);
        hello += message.name;
        add_number(hello, message.type, 8);
        add_number(hello, message.added.size(), 4);
        for (const std::uint64_t hash : message.added) {
            add_number(hello, hash, 8);
        }
    }
    return hello;
}

// The messages of a hello from the other end, one after the other.
struct HelloReader {
    const std::byte* at;
    const std::byte* end;
    std::string_view name{};  // of the message that next() has read
    std::uint64_t type = 0;
    const std::byte* added = nullptr;
    std::size_t added_count = 0;

    bool has(std::uint64_t bytes) const noexcept { return static_cast<std::size_t>(end - at) >= bytes; }

    // False if it is not all there. Of a hello that passed once, every message is.
    bool next() noexcept {
        if (!has(1) || !has(1 + number_at(at, 1) + 12)) {
            return false;
        }
        name = {reinterpret_cast<const char*>(at + 1), static_cast<std::size_t>(number_at(at, 1))};
        at += 1 + name.size();
        type = number_at(at, 8);
        added_count = static_cast<std::size_t>(number_at(at + 8, 4));
        at += 12;
        added = at;
        if (!has(std::uint64_t{added_count} * 8)) {
            return false;
        }
        at += added_count * 8;
        return is_name(name);
    }
    std::uint64_t hash(std::size_t index) const noexcept { return number_at(added + index * 8, 8); }
    bool hashes_ascend() const noexcept {
        for (std::size_t i = 1; i < added_count; ++i) {
            if (hash(i - 1) >= hash(i)) {
                return false;
            }
        }
        return true;
    }
};

// Do the fields that the two ends added come from one line of versions? Then the older end has nothing that the newer one has
// not. Both lists ascend.
inline bool same_line(std::span<const std::uint64_t> ours, const HelloReader& theirs) noexcept {
    std::size_t i = 0;
    std::size_t j = 0;
    std::size_t common = 0;
    while (i != ours.size() && j != theirs.added_count) {
        const std::uint64_t hash = theirs.hash(j);
        common += ours[i] == hash;
        const bool step = ours[i] <= hash;
        j += hash <= ours[i];
        i += step;
    }
    return common == std::min(ours.size(), theirs.added_count);
}

inline XStatus read_hello(std::span<const Greeting> messages, XBytes hello, std::vector<std::string_view>* different) {
    if (different != nullptr) {
        different->clear();
    }
    constexpr std::size_t START = HELLO_MARK.size() + 4;
    const auto is_mark = [&](std::size_t i) { return number_at(hello.data() + i, 1) == HELLO_MARK[i]; };
    if (hello.size() < START || !is_mark(0) || !is_mark(1) || !is_mark(2)) {
        return XErrc::damaged;
    }
    const std::uint64_t count = number_at(hello.data() + HELLO_MARK.size(), 4);
    const HelloReader start{hello.data() + START, hello.data() + hello.size()};
    HelloReader reader = start;
    for (std::uint64_t i = 0; i != count; ++i) {
        if (!reader.next() || !reader.hashes_ascend()) {
            return XErrc::damaged;
        }
    }
    if (reader.at != reader.end) {
        return XErrc::damaged;
    }
    const bool same_format = is_mark(3);
    bool all_match = true;
    for (const Greeting& message : messages) {
        bool matches = true;
        for (reader = start; matches && reader.at != reader.end;) {
            reader.next();
            matches = reader.name != message.name ||
                      (same_format && reader.type == message.type && same_line(message.added, reader));
        }
        if (!matches) {
            all_match = false;
            if (different != nullptr) {
                different->push_back(message.name);
            }
        }
    }
    return all_match ? XErrc::ok : XErrc::wrong_type;
}

}  // namespace image

// What to send first. Ts are the messages this program exchanges on the connection.
template <class... Ts>
std::string handshake_hello() {
    return image::write_hello(image::GREETINGS<Ts...>);
}

// Compares the hello of the other end. ok: every message that both know has the same fields, or one end has a later version
// of it. wrong_type: some have not, and `different` receives their names, those of this program's XBUFFER_MESSAGE lines,
// which are always valid. damaged: not a hello. The bytes may come from anywhere.
template <class... Ts>
XStatus handshake_check(XBytes hello, std::vector<std::string_view>* different = nullptr) {
    return image::read_hello(image::GREETINGS<Ts...>, hello, different);
}

}  // namespace xbuffer
