// The description of a type: the macros that write it, its kinds, fields and offsets, and the fingerprint made of it.
// XBUFFER_RECORD and the C++26 reflection header fill the same description.
// docs/FINGERPRINT.md says what a record may contain and spells the fingerprint out byte by byte.
#pragma once

#include <xbuffer/config.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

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
    // Not std::byte or unsigned char: an array of those may hold any object, so GCC would take every write for one that
    // changes any field of the record. It then copies the fields one by one and reads the heads again in each loop.
    enum class Byte : std::uint8_t {};
    std::array<Byte, N> bytes{};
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

// T of Record<T>. The macros stand inside namespace xbuffer::image, where the name of a user's type, such as Table, can mean
// a type of this library: they use the name only in Record<T> itself, and Argument<Record> after that.
template <class R>
struct Argument;
template <class T>
struct Argument<Record<T>> {
    using type = T;
};

// One specialization per message: `static constexpr std::string_view value`.
template <class T>
struct MessageName;

// Set by XBUFFER_CLIENT_MESSAGE: the message is exchanged with players. Bytes that its content gives up are zeroed at once,
// and its records have no padding, so no form of it carries removed content.
template <class T>
inline constexpr bool TO_PLAYERS = false;

// The version before T, or void. Set by XBUFFER_EVOLVES (xbuffer/ext/evolution.hpp).
template <class T>
inline constexpr std::type_identity<void> EVOLVES_FROM{};
template <class T>
using VersionBefore = typename decltype(EVOLVES_FROM<T>)::type;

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
    const void* start = nullptr;            // record, array: the bytes of T{}. All others start as zeros
    bool evolves = false;                   // record: there is a version before it, `evolves_from`
    const Type* evolves_from = nullptr;

    // Compile-time code asks these: whether a pointer is null is not a constant in builds with -fsanitize.
    constexpr bool has_element() const {
        return kind == Kind::vector || kind == Kind::map || kind == Kind::optional || kind == Kind::array;
    }
    constexpr bool has_value() const { return kind == Kind::map; }
};

constexpr std::uint32_t align_up(std::uint32_t bytes, std::uint32_t align) { return (bytes + align - 1) & ~(align - 1); }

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

// Converts to every type, to count the fields that T{...} takes.
struct AnyValue {
    template <class V>
    operator V() const noexcept;
};
template <class T, std::size_t... I>
consteval bool takes_values(std::index_sequence<I...>) {
    return requires { T{(static_cast<void>(I), AnyValue{})...}; };
}
// A record without a base class and with this number of fields.
template <class T, std::size_t COUNT>
inline constexpr bool HAS_FIELDS = std::is_aggregate_v<T> && takes_values<T>(std::make_index_sequence<COUNT>{}) &&
                                   !takes_values<T>(std::make_index_sequence<COUNT + 1>{});

template <class T>
struct Described;

template <class T>
struct FieldsOf {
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
        static_assert(HAS_FIELDS<T, size>,
                      "XBUFFER_RECORD: it lists every field of the record, and a record is a plain struct without a base class");
        return result;
    }
    static constexpr auto value = list();

    static constexpr bool names_are_valid() {
        for (const Field& field : value) {
            if (!is_name(field.name)) {
                return false;
            }
        }
        return true;
    }
    // Every field stands where the one before it ends, rounded up to its own alignment, and so does the end of the record.
    static constexpr bool layout_is_natural() {
        bool natural = true;
        std::uint32_t end = 0;
        std::uint32_t align = 1;
        Record<T>::each([&]<class V>(Member<V> member) {
            natural = natural && member.offset == align_up(end, alignof(V));
            end = member.offset + static_cast<std::uint32_t>(sizeof(V));
            align = alignof(V) > align ? static_cast<std::uint32_t>(alignof(V)) : align;
        });
        return natural && sizeof(T) == align_up(end, align) && alignof(T) == align;
    }
};

// What a new record has: the default values in its declaration, which have to be constants. It is never destroyed: GCC with
// -fsanitize=undefined does not take the destructor of an std::array of containers for a constant one.
template <class T>
union Constant {
    constexpr Constant() noexcept : value{} {}
    constexpr ~Constant() {}
    T value;
};
template <class T>
inline constexpr Constant<T> START{};

template <class T>
struct Described {
    static consteval Type describe() {
        constexpr Kind kind = kind_of<T>();
        static_assert(sizeof(T) <= 0x7fff'fff8, "XBuffer: a type has at most 2 GiB - 8 bytes");
        Type result{kind, sizeof(T), alignof(T)};
        if constexpr (kind == Kind::record) {
            using Fields = FieldsOf<T>;
            static_assert(Fields::names_are_valid(), "XBUFFER_RECORD: the name of a field is 1 to 255 ASCII characters");
            static_assert(Fields::layout_is_natural(),
                          "XBUFFER_RECORD: it lists every field once, in the order of the record, and the record has no "
                          "bit-fields, no packing and no alignas");
            result.count = static_cast<std::uint32_t>(Fields::value.size());
            result.fields = Fields::value.data();
            result.start = &START<T>.value;
            if constexpr (!std::is_void_v<VersionBefore<T>>) {
                result.evolves = true;
                result.evolves_from = &Described<VersionBefore<T>>::type;
            }
        }
        if constexpr (kind == Kind::vector || kind == Kind::map || kind == Kind::optional || kind == Kind::array) {
            result.element = &Described<typename Container<T>::element>::type;
        }
        if constexpr (kind == Kind::map) {
            result.value = &Described<typename Container<T>::value>::type;
        }
        if constexpr (kind == Kind::array) {
            static_assert(Container<T>::count > 0, "XBuffer: a std::array in a record has at least one element");
            result.count = Container<T>::count;
            result.start = &START<T>.value;
        }
        return result;
    }
    static constexpr Type type = describe();
};

// ---------------------------------------------------------------- what a message may contain

// Decided by the C++ types: in builds with -fsanitize the compiler does not compare the addresses of two descriptions.
template <class T, class... RECORDS_AROUND>
consteval bool contains_itself() {
    constexpr Kind kind = kind_of<T>();
    if constexpr (kind == Kind::record) {
        if constexpr ((std::is_same_v<T, RECORDS_AROUND> || ...)) {
            return true;
        } else {
            bool found = false;
            Record<T>::each([&]<class V>(Member<V>) { found = found || contains_itself<V, T, RECORDS_AROUND...>(); });
            return found;
        }
    } else if constexpr (kind == Kind::map) {
        return contains_itself<typename Container<T>::element, RECORDS_AROUND...>() ||
               contains_itself<typename Container<T>::value, RECORDS_AROUND...>();
    } else if constexpr (kind == Kind::vector || kind == Kind::optional || kind == Kind::array) {
        return contains_itself<typename Container<T>::element, RECORDS_AROUND...>();
    } else {
        return false;
    }
}

// The field with padding behind it, or the number of fields if there is none.
constexpr std::uint32_t padded_field(const Type& record) {
    for (std::uint32_t i = 0; i != record.count; ++i) {
        const std::uint32_t next = i + 1 != record.count ? record.fields[i + 1].offset : record.size;
        if (record.fields[i].offset + record.fields[i].type->size != next) {
            return i;
        }
    }
    return record.count;
}

constexpr bool is_key(const Type& type, bool in_record = false) {
    switch (type.kind) {
    case Kind::unsigned_int:
    case Kind::signed_int:
    case Kind::unsigned_enum:
    case Kind::signed_enum:
        return true;
    case Kind::string:
        return !in_record;
    case Kind::record:
        for (std::uint32_t i = 0; i != type.count; ++i) {
            if (!is_key(*type.fields[i].type, true)) {
                return false;
            }
        }
        return padded_field(type) == type.count;
    default:
        return false;
    }
}

// The rules for one type: `test` gets every type inside a message once for each place where it stands, with the kind of what
// is directly around it.
template <class Test>
constexpr bool all_of(const Type& type, Kind around, Test test) {
    if (!test(type, around)) {
        return false;
    }
    if (type.kind == Kind::record) {
        for (std::uint32_t i = 0; i != type.count; ++i) {
            if (!all_of(*type.fields[i].type, type.kind, test)) {
                return false;
            }
        }
    }
    return (!type.has_element() || all_of(*type.element, type.kind, test)) &&
           (!type.has_value() || all_of(*type.value, type.kind, test));
}

// A name that the compiler prints in the error.
template <std::size_t N>
struct Text {
    consteval explicit Text(std::string_view text) { text.copy(characters, N); }
    char characters[N + 1]{};
};
// Instantiated for the first field of a marked message that has padding behind it.
template <class RECORD, Text FIELD>
consteval void padding_behind() {
    static_assert(sizeof(RECORD) == 0,
                  "XBUFFER_CLIENT_MESSAGE: this RECORD has padding behind this FIELD; padding is not cleared, so fill it "
                  "with a field, for example std::uint32_t reserved");
}
template <class T>
consteval void refuse_padding() {
    constexpr const Type& type = Described<T>::type;
    if constexpr (type.kind == Kind::record) {
        constexpr std::uint32_t at = padded_field(type);
        if constexpr (at != type.count) {
            constexpr std::string_view name = type.fields[at].name;
            padding_behind<T, Text<name.size()>(name)>();
        }
        Record<T>::each([]<class V>(Member<V>) { refuse_padding<V>(); });
    } else if constexpr (type.has_element()) {
        refuse_padding<typename Container<T>::element>();
        if constexpr (type.has_value()) {
            refuse_padding<typename Container<T>::value>();
        }
    }
}

template <class T>
struct DescribedMessage {
    static_assert(requires { sizeof(MessageName<T>); }, "XBuffer: this message has no XBUFFER_MESSAGE line");

    static consteval bool check() {
        constexpr const Type& type = Described<T>::type;
        static_assert(type.kind == Kind::record, "XBuffer: a message is a record");
        constexpr bool finite = !contains_itself<T>();
        static_assert(finite, "XBuffer: a record of this message contains itself; use an index into a list instead");
        if constexpr (finite) {
            constexpr bool spares = all_of(type, Kind::record, [](const Type& inner, Kind around) {
                return inner.kind != Kind::spare || around == Kind::record;
            });
            constexpr bool keys = all_of(type, Kind::record, [](const Type& inner, Kind) {
                return inner.kind != Kind::map || is_key(*inner.element);
            });
            static_assert(spares, "XSpare: it is a direct field of a record, not an element, a key or a value");
            static_assert(keys, "XMap: a record is a key if it has only integers, enums and such records, and no padding");
            if constexpr (TO_PLAYERS<T>) {
                refuse_padding<T>();
            }
        }
        return finite;
    }
    static constexpr bool valid = check();
    static constexpr Message message{MessageName<T>::value, &Described<T>::type, TO_PLAYERS<T>};
};

template <class T>
constexpr const Type& type_of() {
    return Described<T>::type;
}
template <class T>
constexpr const Message& message_of() {
    static_assert(DescribedMessage<T>::valid);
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
        while (type->evolves) {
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

// The messages of the version of XBuffer with distances instead of offsets have fingerprints of the same kind. The two
// characters of the mark in front make all of them different: there a name stands first, and none is so long.
constexpr std::uint64_t fingerprint_of(const Message& message) {
    Fingerprint result;
    result.number('X', 1);
    result.number('O', 1);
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
        using Self = ::xbuffer::image::Argument<Record>::type;    \
        template <class F>                                        \
        static constexpr void each(F&& f) {                       \
            XBUFFER_FOR_EACH(XBUFFER_MEMBER, Self, __VA_ARGS__)   \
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
