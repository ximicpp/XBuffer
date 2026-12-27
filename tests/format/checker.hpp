// A second implementation of the message format, to compare the library with: it includes no header of the library and
// shares no code with it. It is slow and strict, and works on the description of a type that is text:
//
//   game.Unit {id u64, pos {x f32, y f32}, names [string], items <u32 i32>, march ?{target u64}, rgb 3*u16, rest spare16}
//
// Padding inside the records of a program is not looked at; pack() writes zeros there, the library copies what it finds.
// fingerprint() is that of docs/rewrite/FINGERPRINT.md, the rest is docs/rewrite/FORMAT.md: check_compact() decides what the
// untrusted link of docs/rewrite/API.md takes, check_image() finds what is wrong with the memory of a buffer, both read the
// content, and pack() writes the compact form of a content. frames.hpp has fixed messages, the hello and the frames of deltas.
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
    TypePtr entry = {};               // map: the record {first, second}
    std::vector<Field> fields = {};   // record
    TypePtr older = {};               // record: the version before, if it evolved
};

struct Message {
    std::string name;
    TypePtr root;
};

// ---------------------------------------------------------------- the container head: all that depends on its form is here

inline constexpr u32 HEADER = 32;
inline constexpr u32 MAX_USED = 0x7ffffff8;
inline constexpr u32 HEAD = 12;           // bytes of a container head
inline constexpr u32 HEAD_ALIGN = 4;
inline constexpr u32 INLINE_LENGTH = 10;  // of a string that lies in its head
inline constexpr u32 ROOM = 8;            // bytes in front of the elements of a roomy block
inline constexpr u32 PLACE = 4;           // behind each copy of a key in front of the Room of a map

enum class State { empty, exact, inline_string, roomy };

struct Head {
    State state;
    std::int64_t distance;  // from the head to the first element
    u32 size;
    std::string text;       // of an inline string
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

// False if the bytes are no head: something else than 0 in an empty one, or an inline string with a wrong length or rest.
inline bool read_head(const unsigned char* p, bool string, Head& head) {
    const u64 word = read(p, 8);
    head = {static_cast<State>(word & 3), static_cast<std::int64_t>(word & ~u64{3}), static_cast<u32>(read(p + 8, 4)), {}};
    if (head.state == State::empty) {
        return all_zero(p, HEAD);
    }
    if (head.state == State::inline_string) {
        const u32 length = p[0] >> 2;
        if (!string || length == 0 || length > INLINE_LENGTH || !all_zero(p + 1 + length, HEAD - 1 - length)) {
            return false;
        }
        head.size = length;
        head.text.assign(reinterpret_cast<const char*>(p + 1), length);
    }
    return true;
}
inline void write_exact_head(std::string& out, std::size_t at, std::size_t data, u32 size) {
    write(out, at, u64{data - at} | u64{1}, 8);
    write(out, at + 8, size, 4);
}
inline void write_inline_string(std::string& out, std::size_t at, std::string_view text) {
    out[at] = static_cast<char>(2 | text.size() << 2);
    text.copy(&out[at + 1], text.size());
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
            Type t{Kind::vector, HEAD, HEAD_ALIGN};
            t.element = type();
            next(']');
            return std::make_shared<Type>(std::move(t));
        }
        if (c == '<') {
            next('<');
            Type t{Kind::map, HEAD, HEAD_ALIGN};
            t.key = type();
            t.element = type();
            t.entry = record_of({{"first", t.key}, {"second", t.element}});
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
            return std::make_shared<Type>(Type{Kind::string, HEAD, HEAD_ALIGN});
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

// The bytes that describe types, in the words of docs/rewrite/FINGERPRINT.md.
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

// ---------------------------------------------------------------- walking through a message

// Places that a test of damaged messages wants to change.
struct Spot {
    u32 at;
    u32 bytes;
};

struct Block {
    u32 at, bytes;
};

// Reads the content of a message whose header is right. The memory of a buffer may have its blocks anywhere and with room;
// the compact form has every block where pack() puts it. What is wrong is collected in `faults`; after the first fault
// that makes the rest unreadable the walk stops. No byte outside the message is read, however damaged it is.
class Walk {
public:
    Walk(std::string_view message, bool compact)
        : mData(reinterpret_cast<const unsigned char*>(message.data())), mSize(static_cast<u32>(message.size())),
          mCompact(compact), mContent(message.size()) {}

    std::vector<std::string> faults;  // but not roomy blocks
    u32 rooms = 0;                    // blocks with room
    u32 signposts = 0;                // maps that have a place for them in front of their entries
    u32 signposts_in_use = 0;         // and those of them that need them, because the entries are not in order
    std::vector<Spot> spots;          // heads, bools, `has`, keys
    std::vector<Block> blocks;
    std::vector<Spot> padding;        // inside the records of the program, and empty ones

    Value root(const Type& t) {
        mNext = mFirst = static_cast<u32>(HEADER + round_up(t.size, 8));
        mark(0, HEADER);
        Value value = element(t, HEADER);
        zero_if_compact(HEADER + t.size, mFirst, "padding behind the root");
        children(t, HEADER, value);
        return value;
    }

    bool stopped() const { return mStop; }
    // The end of the blocks of a compact message.
    u32 end() const { return mNext; }
    // Is this byte part of the content, or of what describes it?
    const std::vector<bool>& content() const { return mContent; }

private:
    void fault(u32 at, const char* what) { faults.push_back(std::string(what) + " at " + std::to_string(at)); }
    void stop(u32 at, const char* what) {
        fault(at, what);
        mStop = true;
    }
    void mark(u32 at, u32 bytes) { std::fill_n(mContent.begin() + at, bytes, true); }
    void zero(u32 from, u32 to, const char* what) {
        if (!all_zero(mData + from, to - from)) {
            fault(from, what);
        }
    }
    void zero_if_compact(u32 from, u32 to, const char* what) {
        if (mCompact) {
            zero(from, to, what);
        }
    }

    // What lies in the element itself: numbers, text in a head. The blocks come later, in children().
    Value element(const Type& t, u32 at) {
        Value v;
        switch (t.kind) {
            case Kind::record: {
                // Padding is copied as the program left it, and nothing is said about it.
                u32 end = 0;
                for (const Field& f : t.fields) {
                    padding.push_back({at + end, f.offset - end});
                    v.parts.push_back(element(*f.type, at + f.offset));
                    end = f.offset + f.type->size;
                }
                padding.push_back({at + end, t.size - end});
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
                    // The value of an optional without one is 0 in every form, or it would hold a head that nothing owns.
                    if (!all_zero(mData + at, t.element->size)) {
                        fault(at, "a value in an optional that has none");
                    }
                    mark(at, t.element->size);
                } else {
                    v.parts.push_back(element(*t.element, at));
                }
                zero(has + 1, at + t.size, "padding of an optional");
                break;
            }
            case Kind::string:
            case Kind::vector:
            case Kind::map:
                spots.push_back({at, HEAD});
                mark(at, HEAD);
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
    // The library makes the entries of a map, and keeps what is between and behind their two parts at 0.
    Value entry(const Type& map, u32 at) {
        const u32 value = map.entry->fields[1].offset;
        Value v;
        v.parts.push_back(element(*map.key, at));
        v.parts.push_back(element(*map.element, at + value));
        spots.push_back({at, map.key->size});
        zero(at + map.key->size, at + value, "the bytes behind a key");
        zero(at + value + map.element->size, at + map.entry->size, "the bytes behind a value");
        return v;
    }
    void boolean(u32 at) {
        spots.push_back({at, 1});
        mark(at, 1);
        if (mData[at] > 1) {
            fault(at, "a bool that is neither 0 nor 1");
        }
    }

    // The blocks that belong to the element at `at`, in the order of the compact form.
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

    void container(const Type& t, u32 at, Value& v) {
        const bool string = t.kind == Kind::string;
        Head head;
        if (!read_head(mData + at, string, head)) {
            return stop(at, "a head that is none");
        }
        if (head.state == State::empty) {
            return;
        }
        if (head.state == State::inline_string) {
            v.bytes = head.text;
            return;
        }
        const u32 size = string ? 1 : (t.entry ? t.entry : t.element)->size;
        const u64 used = u64{head.size} * size + string;  // a string ends with a zero
        const u32 room_bytes = head.state == State::roomy ? ROOM : 0;
        if (head.distance > MAX_USED || head.distance < -std::int64_t{MAX_USED}) {
            return stop(at, "a head that points outside the message");
        }
        const std::int64_t first = std::int64_t{at} + head.distance;
        std::int64_t start = first - room_bytes;
        if (start < mFirst || start % 8 != 0 || start > mSize || mSize - start < std::int64_t{room_bytes}) {
            return stop(at, "a head that points outside the blocks");
        }
        u64 room = used;
        u64 front = room_bytes;
        bool ordered = true;
        const u32 sign = t.key ? sign_size(t) : 0;
        if (room_bytes != 0) {
            rooms += 1;
            const u64 capacity = read(mData + start, 4);
            u64 signs = read(mData + start + 4, 4);
            ordered = (signs & 1) == 0;
            signs &= ~u64{1};
            room = capacity * size;
            mark(static_cast<u32>(start), ROOM);
            if ((string && room % 8 != 0) || room < used) {
                return stop(static_cast<u32>(start), "the capacity of a block");
            }
            if ((signs != 0 || !ordered) && (sign == 0 || signs != round_up(capacity * sign, 8) || signs > static_cast<u64>(start - mFirst))) {
                return stop(static_cast<u32>(start), "the front of a block");
            }
            signposts += signs != 0;
            signposts_in_use += !ordered;
            front += signs;
            start -= static_cast<std::int64_t>(signs);
        } else if (head.size == 0 && !string) {
            return stop(at, "a block without elements");
        }
        const u64 bytes = front + round_up(room, 8);
        if (bytes > static_cast<u64>(mSize - start)) {
            return stop(at, "a block that ends outside the message");
        }
        if (mCompact) {
            if (start != mNext) {
                return stop(at, "a block that is not where pack() puts it");
            }
            if (string && head.size <= INLINE_LENGTH) {
                return stop(at, "a short string outside its head");
            }
            mNext += static_cast<u32>(bytes);
        }
        mTotal += bytes;
        if (mTotal > mSize) {
            return stop(at, "more blocks than the message has room for");
        }
        const u32 data = static_cast<u32>(first);
        blocks.push_back({static_cast<u32>(start), static_cast<u32>(bytes)});
        mark(data, static_cast<u32>(used));
        zero_if_compact(static_cast<u32>(data + used), static_cast<u32>(static_cast<u64>(start) + bytes), "bytes behind the elements");
        if (string) {
            v.bytes.assign(reinterpret_cast<const char*>(mData + data), head.size);
            if (mData[data + head.size] != 0) {
                fault(data + head.size, "a string without its final zero");
            }
            return;
        }
        std::fill_n(mContent.begin() + data, used, false);  // elements can have padding
        const Type& element_type = t.entry ? *t.entry : *t.element;
        for (u32 i = 0; i != head.size; ++i) {
            v.parts.push_back(t.entry ? entry(t, data + i * size) : element(element_type, data + i * size));
        }
        for (u32 i = 0; i != head.size && !mStop; ++i) {
            children(element_type, data + i * size, v.parts[i]);
        }
        if (!ordered && !mStop) {
            put_in_order(t, v, data, size, sign);
        }
        for (u32 i = 1; t.key && i < head.size && !mStop; ++i) {
            if (compare_keys(*t.key, v.parts[i - 1].parts[0], v.parts[i].parts[0]) >= 0) {
                fault(data + i * size, "a key that is not greater than the one before");
            }
        }
    }

    // What a map with a front has for each entry: the first 8 characters of a string or the bytes of another key, and the
    // place of the entry. Only for values with containers.
    static u32 sign_size(const Type& map) {
        const auto has_container = [](const auto& self, const Type& t) -> bool {
            return t.kind == Kind::string || t.kind == Kind::vector || t.kind == Kind::map || (t.element && self(self, *t.element)) ||
                   std::any_of(t.fields.begin(), t.fields.end(), [&](const Field& f) { return self(self, *f.type); });
        };
        const u32 copy = map.key->kind == Kind::string ? 8 : static_cast<u32>(round_up(map.key->size, 4));
        return has_container(has_container, *map.element) ? copy + PLACE : 0;
    }
    void put_in_order(const Type& map, Value& v, u32 data, u32 size, u32 sign) {
        std::vector<Value> ordered;
        std::vector<bool> seen(v.parts.size());
        for (u32 i = 0; i != v.parts.size(); ++i) {
            const u32 at = data - ROOM - (i + 1) * sign;
            const u64 place = read(mData + at + sign - PLACE, PLACE);
            mark(at, sign);
            if (place % size != 0 || place / size >= seen.size() || seen[place / size]) {
                return stop(at, "a place of an entry");
            }
            Value& entry = v.parts[place / size];
            std::string copy = map.key->kind == Kind::string
                                   ? entry.parts[0].bytes.substr(0, 8)
                                   : std::string(reinterpret_cast<const char*>(mData + data + place), map.key->size);
            copy.resize(sign - PLACE);
            if (std::string_view(reinterpret_cast<const char*>(mData + at), sign - PLACE) != copy) {
                fault(at, "the copy of a key");
            }
            seen[place / size] = true;
            ordered.push_back(std::move(entry));
        }
        v.parts = std::move(ordered);
    }

    const unsigned char* mData;
    u32 mSize;
    bool mCompact;
    bool mStop = false;
    u32 mFirst = 0;  // where the blocks begin
    u32 mNext = 0;   // compact: where the next block has to be
    u64 mTotal = 0;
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

// Steps 2 to 5 of the table in API.md, which both links have in common.
inline Verdict check_header(const Message& message, u64 type, std::string_view bytes, u64 limit = MAX_USED) {
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    if (bytes.size() < HEADER) {
        return Verdict::damaged;
    }
    if (p[0] != 'X' || p[1] != 'B' || p[2] != 1 || read(p + 8, 8) != type) {
        return Verdict::wrong_type;
    }
    const u64 used = read(p + 4, 4);
    if (used != bytes.size() || used % 8 != 0 || used > MAX_USED || used < HEADER + round_up(message.root->size, 8)) {
        return Verdict::damaged;
    }
    return used > limit ? Verdict::over_limit : Verdict::ok;
}

struct Result {
    Verdict verdict = Verdict::ok;
    std::string reason;
    Value content;            // only if the verdict is ok
    std::vector<Spot> spots;  // as far as the message could be read
    std::vector<Spot> padding = {};
};

// What the untrusted link has to say about these bytes.
inline Result check_compact(const Message& message, u64 type, std::string_view bytes, u64 limit = MAX_USED) {
    Result result;
    result.verdict = check_header(message, type, bytes, limit);
    if (result.verdict != Verdict::ok) {
        result.reason = "header";
        return result;
    }
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    if (!(p[3] & 1) || !all_zero(p + 16, 8)) {
        result.verdict = Verdict::not_compact;
        result.reason = "an image";
        return result;
    }
    Walk walk(bytes, true);
    result.content = walk.root(*message.root);
    result.spots = std::move(walk.spots);
    result.padding = std::move(walk.padding);
    if (p[3] != 1) {
        walk.faults.push_back("an unknown flag");
    }
    if (!all_zero(p + 24, 8)) {
        walk.faults.push_back("the reserved bytes of the header");
    }
    if (!walk.stopped() && walk.end() != bytes.size()) {
        walk.faults.push_back("bytes behind the last block");
    }
    if (!walk.faults.empty()) {
        result.verdict = walk.rooms != 0 ? Verdict::damaged_or_not_compact : Verdict::damaged;
        result.reason = walk.faults.front();
    } else if (walk.rooms != 0) {
        result.verdict = Verdict::not_compact;
        result.reason = "a block with room";
    }
    return result;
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
    std::vector<Block> free = {};     // the blocks in the chains, one chain after the other
    u32 roomy = 0;                    // blocks with room
    u32 signposts = 0;                // see Walk
    u32 signposts_in_use = 0;
};

// What is wrong with the memory of a buffer. `marked`: the type is one of messages exchanged with players.
inline Image check_image(const Message& message, u64 type, std::string_view bytes, bool marked) {
    Image image;
    if (const Verdict header = check_header(message, type, bytes); header != Verdict::ok) {
        image.faults.push_back(std::string("header: ") + name_of(header));
        return image;
    }
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
    Walk walk(bytes, false);
    image.content = walk.root(*message.root);
    image.faults = walk.faults;
    image.dead = static_cast<u32>(read(p + 16, 4));
    image.roomy = walk.rooms;
    image.signposts = walk.signposts;
    image.signposts_in_use = walk.signposts_in_use;
    const auto fault = [&](const std::string& what) { image.faults.push_back(what); };
    if (walk.stopped()) {
        return image;
    }
    if (p[3] != (marked ? 1 : 0)) {
        fault("the flags of the header");
    }
    if (!all_zero(p + 24, 8)) {
        fault("the reserved bytes of the header");
    }
    u64 total = HEADER + round_up(message.root->size, 8);
    std::vector<Block> blocks = std::move(walk.blocks);
    for (const Block& b : blocks) {
        total += b.bytes;
    }
    if (total + image.dead != bytes.size()) {
        fault("the live blocks have " + std::to_string(total) + " bytes, the dead ones " + std::to_string(image.dead) +
              ", the message " + std::to_string(bytes.size()));
    }
    // The chains of free blocks: levels ascend, and no chain leads to a block that is in use or in another chain.
    std::vector<bool> content = walk.content();
    constexpr u64 OFFSET = (u64{1} << 28) - 1;
    u64 chained = 0;
    u64 levels = 0;   // the lowest one that may follow
    for (u64 chain = read(p + 20, 4); chain != 0;) {
        if (chain * 8 + 8 > bytes.size()) {
            fault("a chain that leads outside");
            return image;
        }
        const u64 first = read(p + chain * 8, 8);
        const u64 level = first >> 56;
        if (level < levels || level >= 64) {
            fault("the levels of the chains do not ascend");
            return image;
        }
        levels = level + 1;
        for (u64 at = chain; at != 0; at = read(p + at * 8, 8) & OFFSET) {
            const u64 size = (level + 1) * 8;
            if (at * 8 + size <= bytes.size() && at != chain && read(p + at * 8, 8) > OFFSET) {
                fault("a free block that is not the first of its chain and has more than the next one");
            }
            chained += size;
            if (at * 8 + size > bytes.size() || chained > image.dead) {
                fault("a chain that is longer than the dead blocks");
                return image;
            }
            image.free.push_back({static_cast<u32>(at * 8), static_cast<u32>(size)});
            std::fill_n(content.begin() + static_cast<std::ptrdiff_t>(at * 8), 8, true);
        }
        chain = first >> 28 & OFFSET;
    }
    blocks.insert(blocks.end(), image.free.begin(), image.free.end());
    std::sort(blocks.begin(), blocks.end(), [](const Block& a, const Block& b) { return a.at < b.at; });
    u64 end = HEADER + round_up(message.root->size, 8);
    for (const Block& b : blocks) {
        if (b.at < end) {
            fault("two blocks at " + std::to_string(b.at));
        }
        end = u64{b.at} + b.bytes;
    }
    for (std::size_t i = 0; marked && i != bytes.size(); ++i) {
        if (!content[i] && p[i] != 0) {
            fault("a byte at " + std::to_string(i) + " that is neither content nor 0");
            break;
        }
    }
    return image;
}

// The compact form of a content: the only bytes that pack() may write for it.
inline std::string pack(const Message& message, u64 type, const Value& content) {
    std::string out(static_cast<std::size_t>(HEADER + round_up(message.root->size, 8)), '\0');
    const auto put = [&](const auto& self, const Type& t, std::size_t at, const Value& v) -> void {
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
                if (v.bytes.empty()) {
                    break;
                }
                if (v.bytes.size() <= INLINE_LENGTH) {
                    write_inline_string(out, at, v.bytes);
                } else {
                    write_exact_head(out, at, out.size(), static_cast<u32>(v.bytes.size()));
                    out += v.bytes;
                    out.resize(static_cast<std::size_t>(round_up(out.size() + 1, 8)));
                }
                break;
            case Kind::vector:
            case Kind::map: {
                if (v.parts.empty()) {
                    break;
                }
                const Type& element = t.entry ? *t.entry : *t.element;
                const std::size_t data = out.size();
                write_exact_head(out, at, data, static_cast<u32>(v.parts.size()));
                out.resize(static_cast<std::size_t>(round_up(data + u64{element.size} * v.parts.size(), 8)));
                for (std::size_t i = 0; i != v.parts.size(); ++i) {
                    self(self, element, data + i * element.size, v.parts[i]);
                }
                break;
            }
            default:
                v.bytes.copy(&out[at], t.size);
        }
    };
    put(put, *message.root, HEADER, content);
    out[0] = 'X';
    out[1] = 'B';
    out[2] = 1;
    out[3] = 1;
    write(out, 4, out.size(), 4);
    write(out, 8, type, 8);
    return out;
}

}  // namespace checker
