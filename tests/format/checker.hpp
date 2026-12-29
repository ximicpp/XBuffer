// A second implementation of the message format, to compare the library with: it includes no header of the library and
// shares no code with it. It is slow and strict, and works on the description of a type that is text:
//
//   game.Unit {id u64, pos {x f32, y f32}, names [string], items <u32 i32>, march ?{target u64}, rgb 3*u16, rest spare16}
//
// Padding inside the records of a program is not looked at; pack() writes zeros there, the library copies what it finds.
// fingerprint() is that of docs/FINGERPRINT.md, the rest is docs/FORMAT.md, whose rules have their names in the faults:
// check_compact() decides what an untrusted link takes, check_reach() what may be read from one without a copy, check_image()
// finds what is wrong with the memory of a buffer. All three read the content, and pack() writes the compact form of a content.
// frames.hpp has fixed messages, the hello and the frames of deltas.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace checker {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

// ---------------------------------------------------------------- types

enum class Kind : std::uint8_t {  // the numbers are those of the fingerprint
    spare, unsigned_integer, signed_integer, floating, boolean, character, unsigned_enum, signed_enum, string, vector, map,
    optional, record, array
};

struct Type;
using TypePtr = std::shared_ptr<const Type>;

struct Field {
    std::string name;
    TypePtr type;
    u32 offset = 0;
};

struct Type {
    Kind kind;
    u32 size, align;
    u32 count = 1;                    // array
    TypePtr key = {}, element = {};   // vector, optional, array: element. map: both
    std::vector<Field> fields = {};   // record
    TypePtr older = {};               // record: the version before, if it evolved
};

struct Message {
    std::string name;
    TypePtr root;
};

// ---------------------------------------------------------------- the handle of a container: all that depends on its form is here

inline constexpr u32 HEADER = 32;
inline constexpr u32 MAX_USED = 0x7ffffff8;
inline constexpr u32 HANDLE = 8;           // bytes of a handle
inline constexpr u32 HANDLE_ALIGN = 4;
inline constexpr u32 LENGTH_IN_PLACE = 7;  // the longest string that lies in its handle
inline constexpr u32 ROOM = 8;             // bytes in front of the elements of a roomy block
inline constexpr u32 PLACE = 4;            // of a value in a roomy map

enum class State { empty, exact, in_place, roomy };

struct Handle {
    State state;
    u32 at;            // the offset of the first element
    u32 size;
    std::string text;  // of a string in place
};

inline u64 read(const unsigned char* p, u32 bytes) {
    u64 value = 0;
    for (u32 i = 0; i != bytes; ++i) {
        value |= u64{p[i]} << 8 * i;
    }
    return value;
}
inline void write(std::string& out, std::size_t at, u64 value, u32 bytes) {
    for (u32 i = 0; i != bytes; ++i) {
        out[at + i] = static_cast<char>(value >> 8 * i);
    }
}
inline bool all_zero(const unsigned char* p, std::size_t bytes) {
    return std::all_of(p, p + bytes, [](unsigned char c) { return c == 0; });
}

// False if the bytes are no handle: something else than 0 in an empty one, a string in place with a wrong length or rest [B1].
inline bool read_handle(const unsigned char* p, bool string, Handle& handle) {
    const u32 at = static_cast<u32>(read(p, 4));
    handle = {State::empty, at & ~u32{7}, static_cast<u32>(read(p + 4, 4)), {}};
    if (at == 0) {
        return handle.size == 0;
    }
    switch (at & 7) {
        case 0:
            handle.state = State::roomy;
            return true;
        case 1:
            handle.state = State::exact;
            return true;
        case 2:
        case 6: {
            const u32 length = p[0] >> 2;
            if (!string || length == 0 || length > LENGTH_IN_PLACE || !all_zero(p + 1 + length, HANDLE - 1 - length)) {
                return false;
            }
            handle = {State::in_place, 0, length, std::string(reinterpret_cast<const char*>(p + 1), length)};
            return true;
        }
        default:
            return false;
    }
}
inline void write_handle(std::string& out, std::size_t place, State state, std::size_t at, std::size_t size) {
    write(out, place, at + (state == State::exact), 4);
    write(out, place + 4, size, 4);
}
inline void write_in_place(std::string& out, std::size_t place, std::string_view text) {
    out[place] = static_cast<char>(2 + 4 * text.size());
    text.copy(&out[place + 1], text.size());
}

// ---------------------------------------------------------------- the text form of a type

inline u64 round_up(u64 value, u64 align) { return (value + align - 1) / align * align; }

class Parser {
public:
    explicit Parser(std::string_view text) : mText(text) {}

    Message message() {
        Message result;
        result.name = word();
        result.root = type();
        need(peek() == 0 && result.root->kind == Kind::record, "a message is a name and a record");
        return result;
    }

    TypePtr type() {
        const char c = peek();
        if (c == '{') {
            return record();
        }
        if (c == '[') {
            next('[');
            Type t{Kind::vector, HANDLE, HANDLE_ALIGN};
            t.element = type();
            next(']');
            return std::make_shared<Type>(std::move(t));
        }
        if (c == '<') {
            next('<');
            Type t{Kind::map, HANDLE, HANDLE_ALIGN};
            t.key = type();
            t.element = type();
            next('>');
            return std::make_shared<Type>(std::move(t));
        }
        if (c == '?') {
            next('?');
            const TypePtr value = type();
            Type t{Kind::optional, value->size + value->align, value->align};
            t.element = value;
            return std::make_shared<Type>(std::move(t));
        }
        if (c >= '1' && c <= '9') {
            const u32 count = static_cast<u32>(std::stoul(word()));
            next('*');
            const TypePtr element = type();
            Type t{Kind::array, element->size * count, element->align, count};
            t.element = element;
            return std::make_shared<Type>(std::move(t));
        }
        return scalar(word());
    }

private:
    static void need(bool ok, const char* what) {
        if (!ok) {
#if defined(__cpp_exceptions)
            throw std::invalid_argument(std::string("checker: ") + what);
#else
            std::fprintf(stderr, "checker: %s\n", what);
            std::abort();
#endif
        }
    }
    static TypePtr record_of(std::vector<Field> fields) {
        Type t{Kind::record, 0, 1};
        u64 end = 0;
        for (Field& f : fields) {
            f.offset = static_cast<u32>(round_up(end, f.type->align));
            end = u64{f.offset} + f.type->size;
            t.align = std::max(t.align, f.type->align);
        }
        t.size = static_cast<u32>(round_up(end, t.align));
        t.fields = std::move(fields);
        return std::make_shared<Type>(std::move(t));
    }
    TypePtr record() {
        std::vector<Field> fields;
        next('{');
        do {
            std::string name = word();
            fields.push_back({std::move(name), type()});
        } while (accept(','));
        next('}');
        TypePtr result = record_of(std::move(fields));
        if (peek() == 'f' && mText.substr(mAt, 5) == "from ") {
            mAt += 5;
            Type t = *result;
            t.older = record();
            need(t.older->size == t.size && t.older->align == t.align, "a new version has the size of the old one");
            result = std::make_shared<Type>(std::move(t));
        }
        return result;
    }
    static TypePtr scalar(const std::string& word) {
        static constexpr std::pair<std::string_view, Kind> NAMES[] = {
            {"enum_u", Kind::unsigned_enum}, {"enum_i", Kind::signed_enum}, {"u", Kind::unsigned_integer},
            {"i", Kind::signed_integer},     {"f", Kind::floating},
        };
        if (word == "string") {
            return std::make_shared<Type>(Type{Kind::string, HANDLE, HANDLE_ALIGN});
        }
        if (word == "bool" || word == "char") {
            return std::make_shared<Type>(Type{word == "bool" ? Kind::boolean : Kind::character, 1, 1});
        }
        if (word.starts_with("spare")) {
            return std::make_shared<Type>(Type{Kind::spare, static_cast<u32>(std::stoul(word.substr(5))), 1});
        }
        for (const auto& [name, kind] : NAMES) {
            if (word.starts_with(name)) {
                const u32 size = static_cast<u32>(std::stoul(word.substr(name.size()))) / 8;
                need(size == 1 || size == 2 || size == 4 || size == 8, "a number has 1, 2, 4 or 8 bytes");
                return std::make_shared<Type>(Type{kind, size, size});
            }
        }
        need(false, "unknown type");
        return nullptr;
    }
    char peek() {
        while (mAt != mText.size() && (mText[mAt] == ' ' || mText[mAt] == '\n')) {
            ++mAt;
        }
        return mAt == mText.size() ? '\0' : mText[mAt];
    }
    bool accept(char c) {
        const bool yes = peek() == c;
        mAt += yes;
        return yes;
    }
    void next(char c) { need(accept(c), "a type does not read like the one in checker.hpp"); }
    std::string word() {
        peek();
        const std::size_t start = mAt;
        mAt = std::min(mText.find_first_of(" \n,*{}[]<>?", start), mText.size());
        need(mAt != start, "a name is missing");
        return std::string(mText.substr(start, mAt - start));
    }

    std::string_view mText;
    std::size_t mAt = 0;
};

inline Message parse(std::string_view text) { return Parser(text).message(); }

// ---------------------------------------------------------------- the fingerprint

inline const Type& first_version(const Type& record) { return record.older ? first_version(*record.older) : record; }

// The bytes that describe types, in the words of docs/FINGERPRINT.md.
struct Description {
    std::string bytes;

    void number(u64 value, u32 size) {
        bytes.resize(bytes.size() + size);
        write(bytes, bytes.size() - size, value, size);
    }
    void name(const std::string& text) {
        number(text.size(), 2);
        bytes += text;
    }
    void field(const Field& f) {
        name(f.name);
        number(static_cast<u64>(f.type->kind), 1);
        number(f.offset, 4);
        number(f.type->size, 4);
    }
    void fields(const Type& record) {
        const Type& first = first_version(record);
        for (const Field& f : first.fields) {
            if (f.type->kind != Kind::spare) {
                field(f);
                detail(*f.type);
            }
        }
        number(0, 1);
        number(first.size, 4);
    }
    void element(const Type& t) {
        number(static_cast<u64>(t.kind), 1);
        number(t.size, 4);
        detail(t);
    }
    void detail(const Type& t) {
        if (t.kind == Kind::array) {
            number(t.count, 4);
        }
        if (t.key) {
            element(*t.key);
        }
        if (t.element) {
            element(*t.element);
        }
        if (t.kind == Kind::record) {
            fields(t);
        }
    }
    u64 hash() const {
        u64 result = 0xcbf29ce484222325;
        for (const char c : bytes) {
            result = (result ^ static_cast<unsigned char>(c)) * 0x100000001b3;
        }
        return result;
    }
};

inline u64 fingerprint(const Message& message) {
    Description all;
    all.bytes = "XO";
    all.name(message.name);
    all.fields(*message.root);
    return all.hash();
}

// ---------------------------------------------------------------- content

// The content of one value. A scalar, a string and an XSpare are bytes. The parts are the fields of a record, the elements
// of a vector, the entries {key, value} of a map, the value of an optional that has one.
struct Value {
    std::string bytes;
    std::vector<Value> parts;

    friend bool operator==(const Value&, const Value&) = default;
};

inline Value number(u64 value, u32 bytes) {
    Value result;
    result.bytes.resize(bytes);
    write(result.bytes, 0, value, bytes);
    return result;
}
inline Value text(std::string_view text) { return {std::string(text), {}}; }
inline Value parts(std::vector<Value> parts) { return {{}, std::move(parts)}; }

// The order of keys: numbers by value, strings by unsigned bytes and then by length, records field by field.
inline int compare_keys(const Type& t, const Value& a, const Value& b) {
    if (t.kind == Kind::record) {
        for (std::size_t i = 0; i != t.fields.size(); ++i) {
            if (const int order = compare_keys(*t.fields[i].type, a.parts[i], b.parts[i])) {
                return order;
            }
        }
        return 0;
    }
    if (t.kind == Kind::string) {
        return a.bytes.compare(b.bytes);  // char_traits<char> compares as unsigned char
    }
    const auto value = [&](const Value& v) {
        const u64 bits = read(reinterpret_cast<const unsigned char*>(v.bytes.data()), t.size);
        // The sign bit turned round puts negative numbers in front.
        return t.kind == Kind::signed_integer || t.kind == Kind::signed_enum ? bits ^ u64{1} << (8 * t.size - 1) : bits;
    };
    const u64 x = value(a), y = value(b);
    return x < y ? -1 : x > y;
}

// The content in one line. Numbers are decimal; the bytes of a floating point number and of an XSpare are hexadecimal, in the
// order in which they lie; in a string so are characters below a space, `"` and `\`, after a `\x`.
inline std::string dump(const Type& t, const Value& v) {
    std::string out;
    const auto hex = [](std::string& to, char c) {
        to += "0123456789abcdef"[static_cast<unsigned char>(c) >> 4];
        to += "0123456789abcdef"[c & 15];
    };
    const auto list = [&](char open, char close, const auto& each) {
        out += open;
        for (std::size_t i = 0; i != v.parts.size(); ++i) {
            out += i == 0 ? "" : ", ";
            each(i);
        }
        out += close;
    };
    switch (t.kind) {
        case Kind::record:
            list('{', '}', [&](std::size_t i) { out += t.fields[i].name + ' ' + dump(*t.fields[i].type, v.parts[i]); });
            break;
        case Kind::vector:
        case Kind::array:
        case Kind::optional:
            list('[', ']', [&](std::size_t i) { out += dump(*t.element, v.parts[i]); });
            break;
        case Kind::map:
            list('<', '>', [&](std::size_t i) {
                out += dump(*t.key, v.parts[i].parts[0]) + ": " + dump(*t.element, v.parts[i].parts[1]);
            });
            break;
        case Kind::string:
            out = '"';
            for (const char c : v.bytes) {
                if (static_cast<unsigned char>(c) < ' ' || c == '"' || c == '\\') {
                    hex(out += "\\x", c);
                } else {
                    out += c;
                }
            }
            out += '"';
            break;
        case Kind::signed_integer:
        case Kind::signed_enum: {
            const u32 shift = 64 - 8 * t.size;
            const u64 bits = read(reinterpret_cast<const unsigned char*>(v.bytes.data()), t.size);
            out = std::to_string(static_cast<std::int64_t>(bits << shift) >> shift);
            break;
        }
        case Kind::floating:
        case Kind::spare:
            for (const char c : v.bytes) {
                hex(out, c);
            }
            break;
        default:
            out = std::to_string(read(reinterpret_cast<const unsigned char*>(v.bytes.data()), t.size));
    }
    return out;
}

// ---------------------------------------------------------------- the block of a map

inline bool has_container(const Type& t) {
    return t.kind == Kind::string || t.kind == Kind::vector || t.kind == Kind::map || (t.element && has_container(*t.element)) ||
           std::any_of(t.fields.begin(), t.fields.end(), [](const Field& f) { return has_container(*f.type); });
}
// Do the values of this map keep their place when keys come and go?
inline bool values_stay(const Type& map) { return map.element->size > 32 || has_container(*map.element); }

// Where the arrays of a block begin behind its first element, and where the last one ends. Only a map has more than one.
struct Arrays {
    u64 places = 0, values = 0, end = 0;
    bool has_places = false;

    Arrays(const Type& container, u64 capacity, bool roomy) {
        if (!container.key) {
            places = values = end = round_up(capacity * (container.element ? container.element->size : 1), 8);
            return;
        }
        has_places = roomy && values_stay(container);
        places = round_up(capacity * container.key->size, 8);
        values = places + (has_places ? round_up(capacity * PLACE, 8) : 0);
        end = values + round_up(capacity * container.element->size, 8);
    }
};
// The number that says that value `slot` is a hole. 1 says that there is none, and 0 that the places are not in use.
constexpr u64 hole(u64 slot) { return 2 * slot + 3; }

// ---------------------------------------------------------------- walking through a message

// Places that a test of damaged messages wants to change.
struct Spot {
    u32 at;
    u32 bytes;
};

struct Block {
    u32 at, bytes;
};

enum class Form {
    compact,  // every block is where pack() puts it
    reach,    // exact blocks anywhere, which may share bytes
    image     // blocks anywhere, with room or without
};

// Reads the content of a message whose header is right. What is wrong is collected in `faults`; after the first fault
// that makes the rest unreadable the walk stops. No byte outside the message is read, however damaged it is.
class Walk {
public:
    Walk(std::string_view message, Form form)
        : mData(reinterpret_cast<const unsigned char*>(message.data())), mSize(static_cast<u32>(message.size())), mForm(form),
          mContent(message.size()) {}

    std::vector<std::string> faults;  // but not roomy blocks
    u32 rooms = 0;                    // blocks with room
    u32 maps_with_places = 0;         // maps with an array of places
    u32 places_in_use = 0;            // and those of them that use it
    u32 holes = 0;
    std::vector<Spot> spots;          // handles, bools, `has`, keys
    std::vector<Block> blocks;
    std::vector<Spot> padding;        // inside the records of the program, and empty ones

    Value root(const Type& t) {
        mNext = mFirst = static_cast<u32>(HEADER + round_up(t.size, 8));
        mTotal = mFirst;
        mark(0, HEADER);
        Value value = element(t, HEADER);
        zero_if_compact(HEADER + t.size, mFirst, "[C2] the bytes behind the root");
        children(t, HEADER, value);
        return value;
    }

    bool stopped() const { return mStop; }
    // The end of the blocks of a compact message.
    u32 end() const { return mNext; }
    // Is this byte part of the content, or may it have any value although it describes only blocks?
    const std::vector<bool>& content() const { return mContent; }

private:
    void fault(u64 at, const char* what) { faults.push_back(std::string(what) + " at " + std::to_string(at)); }
    void stop(u64 at, const char* what) {
        fault(at, what);
        mStop = true;
    }
    void mark(u64 at, u64 bytes) { std::fill_n(mContent.begin() + static_cast<std::ptrdiff_t>(at), bytes, true); }
    void zero(u64 from, u64 to, const char* what) {
        if (!all_zero(mData + from, static_cast<std::size_t>(to - from))) {
            fault(from, what);
        }
    }
    void zero_if_compact(u64 from, u64 to, const char* what) {
        if (mForm == Form::compact) {
            zero(from, to, what);
        }
    }

    // What lies in the element itself: numbers, and the handles for damage. The content of these comes later, in children().
    Value element(const Type& t, u32 at) {
        Value v;
        switch (t.kind) {
            case Kind::record: {
                // Padding is copied as the program left it, and nothing is said about it.
                const auto gap = [&](u32 from, u32 to) {
                    padding.push_back({at + from, to - from});
                    mark(at + from, to - from);
                };
                u32 end = 0;
                for (const Field& f : t.fields) {
                    gap(end, f.offset);
                    v.parts.push_back(element(*f.type, at + f.offset));
                    end = f.offset + f.type->size;
                }
                gap(end, t.size);
                break;
            }
            case Kind::array:
                for (u32 i = 0; i != t.count; ++i) {
                    v.parts.push_back(element(*t.element, at + i * t.element->size));
                }
                break;
            case Kind::optional: {
                const u32 has = at + t.element->size;
                boolean(has);
                if (mData[has] == 0) {
                    zero_if_compact(at, has, "[C5] a value in an optional that has none");
                    if (mForm != Form::compact) {
                        no_handles(*t.element, at);
                    }
                } else {
                    v.parts.push_back(element(*t.element, at));
                }
                if (mForm != Form::reach) {
                    zero(has + 1, at + t.size, "[C5] the bytes behind an optional");
                }
                break;
            }
            case Kind::string:
            case Kind::vector:
            case Kind::map:
                spots.push_back({at, HANDLE});
                mark(at, HANDLE);
                break;
            case Kind::boolean:
                boolean(at);
                [[fallthrough]];
            default:
                mark(at, t.size);
                v.bytes.assign(reinterpret_cast<const char*>(mData + at), t.size);
        }
        return v;
    }
    void boolean(u32 at) {
        spots.push_back({at, 1});
        mark(at, 1);
        if (mData[at] > 1) {
            fault(at, "[C5] a bool that is neither 0 nor 1");
        }
    }
    // An optional without a value has no handle but empty ones, or a block would have an owner that nobody sees.
    void no_handles(const Type& t, u32 at) {
        if (t.kind == Kind::string || t.kind == Kind::vector || t.kind == Kind::map) {
            zero(at, at + HANDLE, "[C5] a handle in an optional that has no value");
        }
        for (const Field& f : t.fields) {
            no_handles(*f.type, at + f.offset);
        }
        for (u32 i = 0; (t.kind == Kind::array || t.kind == Kind::optional) && i != t.count; ++i) {
            no_handles(*t.element, at + i * t.element->size);
        }
    }

    // The blocks that belong to the element at `at`, in the order of the compact form [C4].
    void children(const Type& t, u32 at, Value& v) {
        if (mStop) {
            return;
        }
        switch (t.kind) {
            case Kind::record:
                for (std::size_t i = 0; i != t.fields.size(); ++i) {
                    children(*t.fields[i].type, at + t.fields[i].offset, v.parts[i]);
                }
                break;
            case Kind::array:
                for (u32 i = 0; i != t.count; ++i) {
                    children(*t.element, at + i * t.element->size, v.parts[i]);
                }
                break;
            case Kind::optional:
                if (!v.parts.empty()) {
                    children(*t.element, at, v.parts[0]);
                }
                break;
            case Kind::string:
            case Kind::vector:
            case Kind::map:
                container(t, at, v);
                break;
            default:
                break;
        }
    }

    void container(const Type& t, u32 place, Value& v) {
        const bool string = t.kind == Kind::string;
        Handle handle;
        if (!read_handle(mData + place, string, handle)) {
            return stop(place, "[B1] a handle that is none");
        }
        if (handle.state == State::empty) {
            return;
        }
        if (handle.state == State::in_place) {
            v.bytes = handle.text;
            return;
        }
        const bool roomy = handle.state == State::roomy;
        const u32 at = handle.at, size = handle.size, in_front = roomy ? ROOM : 0;
        if (at < mFirst + in_front || at > mSize) {
            return stop(place, "[B2] a handle that leads outside the blocks");
        }
        const u32 start = at - in_front;
        u64 capacity = size, free = 0;
        if (roomy) {
            rooms += 1;
            capacity = read(mData + start, 4);
            free = read(mData + start + 4, 4);
            mark(start, ROOM);
            if (capacity < size || capacity == 0 || (string && capacity % 8 != 0)) {
                return stop(start, "[B4] a capacity");
            }
        } else if (size == 0) {
            return stop(place, "[B3] an exact block without elements");
        }
        const Arrays arrays(t, capacity, roomy);
        const u64 bytes = in_front + arrays.end;
        if (bytes > mSize - start) {
            return stop(place, "[B2] a block that ends outside the message");
        }
        if (free != 0 && !arrays.has_places) {
            return stop(start, "[P1] the second number of a room");
        }
        if (mForm == Form::compact) {
            if (start != mNext) {
                return stop(place, "[C4] a block that is not where pack() puts it");
            }
            if (string && size <= LENGTH_IN_PLACE) {
                return stop(place, "[C3] a short string outside its handle");
            }
            mNext += static_cast<u32>(bytes);
        }
        mTotal += bytes;
        if (mTotal > mSize) {
            return stop(place, "[B2] more blocks than the message has bytes");
        }
        blocks.push_back({start, static_cast<u32>(bytes)});
        if (string) {
            mark(at, size);
            v.bytes.assign(reinterpret_cast<const char*>(mData + at), size);
            zero_if_compact(u64{at} + size, at + arrays.end, "[C2] the bytes behind a string");
        } else if (t.key) {
            entries(t, handle, arrays, static_cast<u32>(capacity), free, v);
        } else {
            const u32 stride = t.element->size;
            for (u32 i = 0; i != size; ++i) {
                v.parts.push_back(element(*t.element, at + i * stride));
            }
            for (u32 i = 0; i != size; ++i) {
                children(*t.element, at + i * stride, v.parts[i]);
            }
            zero_if_compact(u64{at} + u64{size} * stride, at + arrays.end, "[C2] the bytes behind the elements");
        }
    }

    void entries(const Type& t, const Handle& map, const Arrays& arrays, u32 capacity, u64 free, Value& v) {
        const u32 key = t.key->size, value = t.element->size;
        const u32 values = static_cast<u32>(map.at + arrays.values);
        std::vector<u32> slots(map.size);   // which value belongs to each key
        for (u32 i = 0; i != map.size; ++i) {
            slots[i] = i;
        }
        if (arrays.has_places) {
            maps_with_places += 1;
            const u32 places = static_cast<u32>(map.at + arrays.places);
            mark(places, arrays.values - arrays.places);
            if (free != 0 && !read_places(places, values, value, capacity, free, slots)) {
                return;
            }
        }
        for (u32 i = 0; i != map.size; ++i) {
            spots.push_back({map.at + i * key, key});
            Value entry;
            entry.parts.push_back(element(*t.key, map.at + i * key));
            entry.parts.push_back(element(*t.element, values + slots[i] * value));
            v.parts.push_back(std::move(entry));
        }
        zero_if_compact(u64{map.at} + u64{map.size} * key, map.at + arrays.places, "[C2] the bytes behind the keys");
        zero_if_compact(u64{values} + u64{map.size} * value, map.at + arrays.end, "[C2] the bytes behind the values");
        for (u32 i = 0; i != map.size; ++i) {
            children(*t.key, map.at + i * key, v.parts[i].parts[0]);
            if (mForm == Form::image && t.key->kind == Kind::string) {
                key_string(map.at + i * key);
            }
        }
        for (u32 i = 1; mForm != Form::reach && i < map.size && !mStop; ++i) {
            if (compare_keys(*t.key, v.parts[i - 1].parts[0], v.parts[i].parts[0]) >= 0) {
                fault(map.at + i * key, "[P3] a key that is not greater than the one before");
            }
        }
        for (u32 i = 0; i != map.size; ++i) {
            children(*t.element, values + slots[i] * value, v.parts[i].parts[1]);
        }
    }

    void key_string(u32 place) {
        Handle handle;
        const bool right = read_handle(mData + place, true, handle) &&
                           (handle.state == State::empty || handle.state == State::in_place ||
                            (handle.state == State::exact && handle.size > LENGTH_IN_PLACE));
        if (!right && !mStop) {
            fault(place, "[P4] the block of a key");
        }
    }

    // The slots of the values, and the holes between them [P2].
    bool read_places(u32 places, u32 values, u32 stride, u32 capacity, u64 free, std::vector<u32>& slots) {
        places_in_use += 1;
        std::vector<bool> used(capacity);
        u32 count = 0;
        const auto use = [&](u64 slot) {
            if (slot >= capacity || used[static_cast<std::size_t>(slot)]) {
                return false;
            }
            used[static_cast<std::size_t>(slot)] = true;
            ++count;
            return true;
        };
        for (std::size_t i = 0; i != slots.size(); ++i) {
            const u32 at = places + static_cast<u32>(i) * PLACE;
            const u64 place = read(mData + at, PLACE);
            if (place % stride != 0 || !use(place / stride)) {
                stop(at, "[P2] the place of a value");
                return false;
            }
            slots[i] = static_cast<u32>(place / stride);
        }
        for (u64 next = free; next != 1;) {
            if (next % 2 == 0 || !use((next - 3) / 2)) {
                stop(places, "[P2] a hole");
                return false;
            }
            const u32 at = values + static_cast<u32>((next - 3) / 2) * stride;
            mark(at, 4);
            next = read(mData + at, 4);
            ++holes;
        }
        if (std::find(used.begin(), used.end(), false) != used.begin() + count) {
            stop(places, "[P2] a gap between the values");
            return false;
        }
        return true;
    }

    const unsigned char* mData;
    u32 mSize;
    Form mForm;
    bool mStop = false;
    u32 mFirst = 0;  // where the blocks begin
    u32 mNext = 0;   // compact: where the next block has to be
    u64 mTotal = 0;  // the header, the root and all blocks
    std::vector<bool> mContent;
};

// ---------------------------------------------------------------- verdicts

enum class Verdict {
    ok, damaged, wrong_type, over_limit, not_compact,
    damaged_or_not_compact  // several faults: the library may name either
};

inline const char* name_of(Verdict verdict) {
    static constexpr const char* NAMES[] = {"ok",          "damaged",    "wrong_type", "over_limit", "not_compact",
                                            "damaged or not_compact"};
    return NAMES[static_cast<int>(verdict)];
}

// M1 to M3, in the order of the steps 2 to 5 in receiver.hpp, which both links have in common.
inline Verdict check_header(const Message& message, u64 type, std::string_view bytes, u64 limit = MAX_USED) {
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    if (bytes.size() < HEADER) {
        return Verdict::damaged;
    }
    if (p[0] != 'X' || p[1] != 'O' || p[2] != 1 || read(p + 8, 8) != type) {
        return Verdict::wrong_type;
    }
    const u64 used = read(p + 4, 4);
    if (used != bytes.size() || used % 8 != 0 || used > MAX_USED || used < HEADER + round_up(message.root->size, 8)) {
        return Verdict::damaged;
    }
    return used > limit ? Verdict::over_limit : Verdict::ok;
}

// The header of these bytes, which are the message.
inline void write_header(std::string& message, u64 type, bool clean, u64 dead = 0) {
    write(message, 0, u64{'X'} | u64{'O'} << 8 | u64{1} << 16 | u64{clean} << 24 | u64{message.size()} << 32, 8);
    write(message, 8, type, 8);
    write(message, 16, dead, 8);
    write(message, 24, 0, 8);
}

struct Result {
    Verdict verdict = Verdict::ok;
    std::string reason;
    Value content;            // only if the verdict is ok
    std::vector<Spot> spots;  // as far as the message could be read
    std::vector<Spot> padding = {};
    std::size_t faults = 0;   // `reason` is the first one
};

// What the untrusted link has to say about these bytes: load() and commit() with Form::compact. view() may take more, but nothing
// that has a fault with Form::reach.
inline Result check_compact(const Message& message, u64 type, std::string_view bytes, u64 limit = MAX_USED,
                            Form form = Form::compact) {
    Result result;
    result.verdict = check_header(message, type, bytes, limit);
    if (result.verdict != Verdict::ok) {
        result.reason = "header";
        return result;
    }
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    if ((p[3] & 1) == 0 || !all_zero(p + 16, 4)) {
        result.verdict = Verdict::not_compact;
        result.reason = "[C1] an image";
        return result;
    }
    Walk walk(bytes, form);
    result.content = walk.root(*message.root);
    result.spots = std::move(walk.spots);
    result.padding = std::move(walk.padding);
    if (form == Form::compact) {
        if (p[3] != 1 || !all_zero(p + 20, 12)) {
            walk.faults.push_back("[C1] the flags or the reserved bytes of the header");
        }
        if (!walk.stopped() && walk.end() != bytes.size()) {
            walk.faults.push_back("[C4] bytes behind the last block");
        }
    }
    if (!walk.faults.empty()) {
        result.verdict = walk.rooms != 0 ? Verdict::damaged_or_not_compact : Verdict::damaged;
        result.reason = walk.faults.front();
        result.faults = walk.faults.size();
    } else if (walk.rooms != 0) {
        result.verdict = Verdict::not_compact;
        result.reason = "[C3] a block with room";
    }
    return result;
}
inline Result check_reach(const Message& message, u64 type, std::string_view bytes, u64 limit = MAX_USED) {
    return check_compact(message, type, bytes, limit, Form::reach);
}

// The bytes that depend on the content alone: of a message that was read, with zeros in the padding of its records.
inline std::string without_padding(const Result& result, std::string bytes) {
    for (const Spot& gap : result.padding) {
        std::fill_n(bytes.begin() + gap.at, gap.bytes, '\0');
    }
    return bytes;
}

struct Image {
    std::vector<std::string> faults;  // empty: all is as it has to be
    Value content;
    u32 dead = 0;                     // as the header says
    u32 live = 0;                     // the header, the root and all blocks in use
    u32 roomy = 0;                    // blocks with room
    u32 maps_with_places = 0;         // see Walk
    u32 places_in_use = 0;
    u32 holes = 0;
    std::vector<u32> links = {};      // `marked`: the places in dead blocks, multiples of 8, whose 8 bytes are not 0
};

// What is wrong with the memory of a buffer. `marked`: the type is one of messages exchanged with players.
inline Image check_image(const Message& message, u64 type, std::string_view bytes, bool marked) {
    Image image;
    if (const Verdict header = check_header(message, type, bytes); header != Verdict::ok) {
        image.faults.push_back(std::string("header: ") + name_of(header));
        return image;
    }
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    Walk walk(bytes, Form::image);
    image.content = walk.root(*message.root);
    image.faults = walk.faults;
    image.dead = static_cast<u32>(read(p + 16, 4));
    image.roomy = walk.rooms;
    image.maps_with_places = walk.maps_with_places;
    image.places_in_use = walk.places_in_use;
    image.holes = walk.holes;
    const auto fault = [&](const std::string& what) { image.faults.push_back(what); };
    if (walk.stopped()) {
        return image;
    }
    if (p[3] != (marked ? 1 : 0)) {
        fault("the flags of the header");
    }
    if (!all_zero(p + 20, 12)) {
        fault("the reserved bytes of the header");
    }
    std::vector<Block> blocks = std::move(walk.blocks);
    std::sort(blocks.begin(), blocks.end(), [](const Block& a, const Block& b) { return a.at < b.at; });
    u32 end = static_cast<u32>(HEADER + round_up(message.root->size, 8));
    image.live = end;
    // With CLEAN what is no content is 0. In a dead block all but the first 8 bytes; but nothing says where one dead block ends and
    // the next one begins, so of these the image only shows which are not 0.
    const std::vector<bool>& content = walk.content();
    const auto look_at = [&](std::size_t from, std::size_t to, bool dead) {
        for (std::size_t at = from; marked && at != to; at += 8) {
            for (std::size_t i = at; i != at + 8; ++i) {
                if (!content[i] && p[i] != 0) {
                    if (dead) {
                        image.links.push_back(static_cast<u32>(at));
                    } else {
                        fault("a byte at " + std::to_string(i) + " that is neither content nor 0");
                    }
                    break;
                }
            }
        }
    };
    look_at(HEADER, end, false);
    for (const Block& b : blocks) {
        if (b.at < end) {
            fault("[B2] two blocks at " + std::to_string(b.at));
            return image;
        }
        look_at(end, b.at, true);
        look_at(b.at, b.at + b.bytes, false);
        end = b.at + b.bytes;
        image.live += b.bytes;
    }
    look_at(end, bytes.size(), true);
    if (u64{image.live} + image.dead > bytes.size()) {
        fault("[F1] the live blocks have " + std::to_string(image.live) + " bytes, the dead ones " + std::to_string(image.dead) +
              ", the message " + std::to_string(bytes.size()));
    }
    return image;
}

// The compact form of a content: the only bytes that pack() may write for it.
inline std::string pack(const Message& message, u64 type, const Value& content) {
    std::string out(static_cast<std::size_t>(HEADER + round_up(message.root->size, 8)), '\0');
    // The walk of rule C4: the block of a container comes to the end of what is there, and at once all that is below it.
    const auto place = [&](const auto& self, const Type& t, std::size_t at, const Value& v) -> void {
        switch (t.kind) {
            case Kind::record:
                for (std::size_t i = 0; i != t.fields.size(); ++i) {
                    self(self, *t.fields[i].type, at + t.fields[i].offset, v.parts[i]);
                }
                break;
            case Kind::array:
                for (u32 i = 0; i != t.count; ++i) {
                    self(self, *t.element, at + i * t.element->size, v.parts[i]);
                }
                break;
            case Kind::optional:
                if (!v.parts.empty()) {
                    out[at + t.element->size] = 1;
                    self(self, *t.element, at, v.parts[0]);
                }
                break;
            case Kind::string:
            case Kind::vector:
            case Kind::map: {
                const std::size_t size = t.kind == Kind::string ? v.bytes.size() : v.parts.size();
                if (size == 0) {
                    break;
                }
                if (t.kind == Kind::string && size <= LENGTH_IN_PLACE) {
                    write_in_place(out, at, v.bytes);
                    break;
                }
                const std::size_t block = out.size();
                const Arrays arrays(t, size, false);
                write_handle(out, at, State::exact, block, size);
                out.resize(block + static_cast<std::size_t>(arrays.end));
                v.bytes.copy(&out[block], v.bytes.size());
                const std::size_t values = block + static_cast<std::size_t>(arrays.values);
                for (std::size_t i = 0; i != v.parts.size(); ++i) {
                    t.key ? self(self, *t.key, block + i * t.key->size, v.parts[i].parts[0])
                          : self(self, *t.element, block + i * t.element->size, v.parts[i]);
                }
                for (std::size_t i = 0; t.key && i != v.parts.size(); ++i) {
                    self(self, *t.element, values + i * t.element->size, v.parts[i].parts[1]);
                }
                break;
            }
            default:
                v.bytes.copy(&out[at], t.size);
        }
    };
    place(place, *message.root, HEADER, content);
    write_header(out, type, true);
    return out;
}

}  // namespace checker
