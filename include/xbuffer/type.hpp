// The description of a type: the macros that write it, its kinds, fields and offsets, and the fingerprint made of it.
// XBUFFER_RECORD and the C++26 reflection header fill the same description.
// docs/rewrite/FINGERPRINT.md says what a record may contain and spells the fingerprint out byte by byte.
#pragma once

#include <xbuffer/config.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace xbuffer {

class XString;
template <class T>
class XVector;
template <class K, class V>
class XMap;
template <class T>
class XOptional;

// Bytes kept for the fields of later versions, a direct member of a record. Not part of the fingerprint; the size of the
// record is, so a later version takes its fields from these bytes (xbuffer/ext/evolution.hpp).
template <std::uint32_t N>
struct XSpare {
    static_assert(N > 0, "XSpare: it needs at least one byte");
    std::array<std::byte, N> bytes{};
};

namespace image {

// ---------------------------------------------------------------- written by the macros

// One field in Record<T>::each().
template <class V>
struct Member {
    using type = V;
    std::string_view name;
    std::uint32_t offset;
};

// One specialization per record. each(f) calls f(Member<V>{name, offset}) for every field, in the order of the record.
template <class T>
struct Record;

// One specialization per message: `static constexpr std::string_view value`.
template <class T>
struct MessageName;

// Set by XBUFFER_CLIENT_MESSAGE: the message is exchanged with players. Bytes that its content gives up are zeroed at once,
// and its records have no padding, so no form of it carries removed content.
template <class T>
inline constexpr bool TO_PLAYERS = false;

// The version before T, or void. Set by XBUFFER_EVOLVES (xbuffer/ext/evolution.hpp).
template <class T>
struct EvolvesFrom {
    using type = void;
};

// A name is 1 to 255 printable ASCII characters, without spaces.
constexpr bool is_name(std::string_view name) {
    for (const char c : name) {
        if (c <= ' ' || c > '~') {
            return false;
        }
    }
    return !name.empty() && name.size() <= 255;
}

// The integers of a record, 1 to 8 bytes: not bool, char and the character types, and not the wider ones some compilers have.
template <class T>
inline constexpr bool IS_INTEGER =
    std::is_integral_v<T> && sizeof(T) <= 8 && !std::is_same_v<T, bool> && !std::is_same_v<T, char> &&
    !std::is_same_v<T, wchar_t> && !std::is_same_v<T, char8_t> && !std::is_same_v<T, char16_t> &&
    !std::is_same_v<T, char32_t>;

template <class T, bool = std::is_enum_v<T>>
inline constexpr bool IS_INTEGER_ENUM = false;
template <class T>
inline constexpr bool IS_INTEGER_ENUM<T, true> = IS_INTEGER<std::underlying_type_t<T>>;

// ---------------------------------------------------------------- the description

// The numbers are part of the fingerprint.
enum class Kind : std::uint8_t {
    spare = 0,  // XSpare
    unsigned_int = 1,
    signed_int = 2,
    floating = 3,
    boolean = 4,
    character = 5,  // char
    unsigned_enum = 6,
    signed_enum = 7,
    string = 8,
    vector = 9,
    map = 10,
    optional = 11,
    record = 12,
    array = 13,  // std::array
};

struct Field;

// A constant for a C++ type; C# builds the same at run time.
struct Type {
    Kind kind;
    std::uint32_t size;
    std::uint32_t align;
    std::uint32_t count = 0;                // array: its elements. record: its fields, with XSpare
    const Type* element = nullptr;          // vector, optional, array: the element. map: the key
    const Type* value = nullptr;            // map: the value
    const Field* fields = nullptr;          // record: `count` fields, in the order of their offsets
    const Type* evolves_from = nullptr;     // record: the version before
};

struct Field {
    std::string_view name;
    std::uint32_t offset;
    const Type* type;
};

struct Message {
    std::string_view name;
    const Type* type;
    bool to_players;
};

template <class T>
struct Container {
    static constexpr Kind kind = Kind::record;  // not one
};
template <>
struct Container<XString> {
    static constexpr Kind kind = Kind::string;
};
template <class T>
struct Container<XVector<T>> {
    static constexpr Kind kind = Kind::vector;
    using element = T;
};
template <class K, class V>
struct Container<XMap<K, V>> {
    static constexpr Kind kind = Kind::map;
    using element = K;
    using value = V;
};
template <class T>
struct Container<XOptional<T>> {
    static constexpr Kind kind = Kind::optional;
    using element = T;
};
template <class T, std::size_t N>
struct Container<std::array<T, N>> {
    static constexpr Kind kind = Kind::array;
    static constexpr std::uint32_t count = N;
    using element = T;
};
template <std::uint32_t N>
struct Container<XSpare<N>> {
    static constexpr Kind kind = Kind::spare;
};

template <class T>
consteval Kind kind_of() {
    static_assert(std::is_same_v<T, std::remove_cv_t<T>>, "XBuffer: a field is not const or volatile");
    if constexpr (std::is_same_v<T, bool>) {
        return Kind::boolean;
    } else if constexpr (std::is_same_v<T, char>) {
        return Kind::character;
    } else if constexpr (std::is_enum_v<T>) {
        static_assert(requires { T{0}; }, "XBuffer: an enum in a record names its underlying type");
        static_assert(IS_INTEGER_ENUM<T>, "XBuffer: the underlying type of an enum is an integer, not bool or char");
        return std::is_signed_v<std::underlying_type_t<T>> ? Kind::signed_enum : Kind::unsigned_enum;
    } else if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double>) {
        return Kind::floating;
    } else if constexpr (IS_INTEGER<T>) {
        return std::is_signed_v<T> ? Kind::signed_int : Kind::unsigned_int;
    } else {
        static_assert(std::is_class_v<T> && !std::is_union_v<T>,
                      "XBuffer: a field is an integer of up to 8 bytes, bool, char, float, double, an enum, a container of "
                      "XBuffer, std::array or a record");
        return Container<T>::kind;
    }
}

template <class T>
struct Described {
    static consteval auto list() {
        static_assert(requires { sizeof(Record<T>); }, "XBuffer: this record has no XBUFFER_RECORD line");
        constexpr std::size_t size = [] {
            std::size_t n = 0;
            Record<T>::each([&](auto) { ++n; });
            return n;
        }();
        std::array<Field, size> result{};
        std::size_t at = 0;
        Record<T>::each([&]<class V>(Member<V> member) {
            result[at++] = {member.name, member.offset, &Described<V>::type};
        });
        return result;
    }

    static constexpr bool names_are_valid() {
        for (const Field& field : fields) {
            if (!is_name(field.name)) {
                return false;
            }
        }
        return true;
    }

    static consteval Type describe() {
        constexpr Kind kind = kind_of<T>();
        Type result{kind, sizeof(T), alignof(T)};
        if constexpr (kind == Kind::record) {
            static_assert(names_are_valid(), "XBUFFER_RECORD: the name of a field is 1 to 255 ASCII characters");
            result.count = static_cast<std::uint32_t>(fields.size());
            result.fields = fields.data();
            if constexpr (!std::is_void_v<typename EvolvesFrom<T>::type>) {
                result.evolves_from = &Described<typename EvolvesFrom<T>::type>::type;
            }
        }
        if constexpr (kind == Kind::vector || kind == Kind::map || kind == Kind::optional || kind == Kind::array) {
            result.element = &Described<typename Container<T>::element>::type;
        }
        if constexpr (kind == Kind::map) {
            result.value = &Described<typename Container<T>::value>::type;
        }
        if constexpr (kind == Kind::array) {
            result.count = Container<T>::count;
        }
        return result;
    }

    static constexpr auto fields = [] {
        if constexpr (kind_of<T>() == Kind::record) {
            return list();
        } else {
            return std::array<Field, 1>{};
        }
    }();
    static constexpr Type type = describe();
};

template <class T>
struct DescribedMessage {
    static_assert(requires { sizeof(MessageName<T>); }, "XBuffer: this message has no XBUFFER_MESSAGE line");
    static constexpr Message message{MessageName<T>::value, &Described<T>::type, TO_PLAYERS<T>};
};

template <class T>
constexpr const Type& type_of() {
    return Described<T>::type;
}
template <class T>
constexpr const Message& message_of() {
    return DescribedMessage<T>::message;
}

// ---------------------------------------------------------------- the fingerprint

// FNV-1a with 64 bits. Integers go in with their lowest byte first.
struct Fingerprint {
    std::uint64_t hash = 0xcbf2'9ce4'8422'2325;

    constexpr void number(std::uint32_t value, int bytes) {
        for (int i = 0; i != bytes; ++i) {
            hash = (hash ^ (value >> (8 * i) & 0xff)) * 0x100'0000'01b3;
        }
    }
    constexpr void name(std::string_view text) {
        number(static_cast<std::uint32_t>(text.size()), 2);
        for (const char c : text) {
            number(static_cast<unsigned char>(c), 1);
        }
    }
    // What stands behind the kind and the size of a field or an element.
    constexpr void detail(const Type& type) {
        switch (type.kind) {
        case Kind::vector:
        case Kind::optional:
            element(*type.element);
            break;
        case Kind::map:
            element(*type.element);
            element(*type.value);
            break;
        case Kind::array:
            number(type.count, 4);
            element(*type.element);
            break;
        case Kind::record:
            record(type);
            break;
        default:
            break;
        }
    }
    constexpr void element(const Type& type) {
        number(static_cast<std::uint32_t>(type.kind), 1);
        number(type.size, 4);
        detail(type);
    }
    constexpr void record(const Type& latest) {
        const Type* type = &latest;
        while (type->evolves_from != nullptr) {
            type = type->evolves_from;
        }
        for (std::uint32_t i = 0; i != type->count; ++i) {
            const Field& field = type->fields[i];
            if (field.type->kind != Kind::spare) {
                name(field.name);
                number(static_cast<std::uint32_t>(field.type->kind), 1);
                number(field.offset, 4);
                number(field.type->size, 4);
                detail(*field.type);
            }
        }
        number(0, 1);
        number(type->size, 4);
    }
};

constexpr std::uint64_t fingerprint_of(const Message& message) {
    Fingerprint result;
    result.name(message.name);
    result.record(*message.type);
    return result.hash;
}

// ---------------------------------------------------------------- keys

// What a map takes as a key: an integer, an enum, an XString, or a record of integers, enums and such records without
// padding. Whether a record is one is checked together with the message that contains the map.
template <class K>
inline constexpr bool IS_KEY =
    std::is_same_v<K, std::remove_cv_t<K>> &&
    (IS_INTEGER<K> || IS_INTEGER_ENUM<K> || std::is_same_v<K, XString> ||
     (std::is_class_v<K> && std::is_trivially_copyable_v<K>));

}  // namespace image

// Identifies a message: its name, and the names, offsets, sizes and kinds of all its fields. Two programs exchange a
// message if their fingerprints are equal.
template <class T>
constexpr std::uint64_t fingerprint() {
    constexpr std::uint64_t value = image::fingerprint_of(image::message_of<T>());
    return value;
}

}  // namespace xbuffer

// ---------------------------------------------------------------- the macros, all at global namespace scope

// The fields of a record, every one of them, in the order of the record.
#define XBUFFER_RECORD(T, ...)                                    \
    template <>                                                   \
    struct xbuffer::image::Record<T> {                            \
        template <class F>                                        \
        static constexpr void each(F&& f) {                       \
            XBUFFER_FOR_EACH(XBUFFER_MEMBER, T, __VA_ARGS__)      \
        }                                                         \
    };

// A record that is sent by itself. The name is what both ends know it by; it stays when the C++ type is renamed.
#define XBUFFER_MESSAGE(T, NAME)                                                                               \
    template <>                                                                                                \
    struct xbuffer::image::MessageName<T> {                                                                    \
        static_assert(xbuffer::image::is_name(NAME), "XBUFFER_MESSAGE: a name is 1 to 255 ASCII characters");  \
        static constexpr std::string_view value = NAME;                                                        \
    };

// A message exchanged with players, in either direction.
#define XBUFFER_CLIENT_MESSAGE(T, NAME) \
    XBUFFER_MESSAGE(T, NAME)            \
    template <>                         \
    inline constexpr bool xbuffer::image::TO_PLAYERS<T> = true;

#define XBUFFER_MEMBER(T, NAME) f(::xbuffer::image::Member<decltype(T::NAME)>{#NAME, offsetof(T, NAME)});

// Up to 256 fields.
#define XBUFFER_PARENS ()
#define XBUFFER_EXPAND(...) XBUFFER_EXPAND4(XBUFFER_EXPAND4(XBUFFER_EXPAND4(XBUFFER_EXPAND4(__VA_ARGS__))))
#define XBUFFER_EXPAND4(...) XBUFFER_EXPAND3(XBUFFER_EXPAND3(XBUFFER_EXPAND3(XBUFFER_EXPAND3(__VA_ARGS__))))
#define XBUFFER_EXPAND3(...) XBUFFER_EXPAND2(XBUFFER_EXPAND2(XBUFFER_EXPAND2(XBUFFER_EXPAND2(__VA_ARGS__))))
#define XBUFFER_EXPAND2(...) XBUFFER_EXPAND1(XBUFFER_EXPAND1(XBUFFER_EXPAND1(XBUFFER_EXPAND1(__VA_ARGS__))))
#define XBUFFER_EXPAND1(...) __VA_ARGS__
#define XBUFFER_FOR_EACH(MACRO, T, ...) XBUFFER_EXPAND(XBUFFER_NEXT(MACRO, T, __VA_ARGS__))
#define XBUFFER_NEXT(MACRO, T, FIRST, ...) \
    MACRO(T, FIRST) __VA_OPT__(XBUFFER_AGAIN XBUFFER_PARENS(MACRO, T, __VA_ARGS__))
#define XBUFFER_AGAIN() XBUFFER_NEXT
