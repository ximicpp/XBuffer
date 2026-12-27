// The smaller things that programs exchange, written from docs/rewrite/FORMAT.md alone like checker.hpp: fixed messages, the
// hello of the handshake, and the frames of deltas. The names in brackets are those of the rules there.
#pragma once

#include "checker.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace checker {

inline u64 number_at(std::string_view bytes, std::size_t at, u32 size) {
    return read(reinterpret_cast<const unsigned char*>(bytes.data()) + at, size);
}
inline void append_number(std::string& out, u64 value, u32 size) {
    out.resize(out.size() + size);
    write(out, out.size() - size, value, size);
}

// ---------------------------------------------------------------- fixed messages

inline constexpr u32 FIXED_HEADER = 16;

// The content, or the reason why the untrusted link refuses these bytes.
inline Result check_fixed(const Message& message, u64 type, std::string_view bytes) {
    const u32 size = message.root->size;
    Result result;
    result.verdict = Verdict::damaged;
    if (bytes.size() != FIXED_HEADER + size || bytes.substr(0, 4) != std::string_view("XF\1\0", 4) ||
        number_at(bytes, 4, 4) != size || number_at(bytes, 8, 8) != type) {
        result.reason = "[X1] the header or the size";
        return result;
    }
    // The record follows the rules of one in a compact message, which is this one:
    std::string same(static_cast<std::size_t>(HEADER + round_up(size, 8)), '\0');
    write(same, 0, u64{'X'} | u64{'B'} << 8 | 1 << 16 | 1 << 24 | same.size() << 32, 8);
    write(same, 8, type, 8);
    bytes.substr(FIXED_HEADER).copy(&same[HEADER], size);
    result = check_compact(message, type, same);
    if (result.verdict == Verdict::ok && without_padding(result, same) != same) {
        result.verdict = Verdict::damaged;
        result.reason = "[X2] padding";
    }
    return result;
}

inline std::string write_fixed(const Message& message, u64 type, const Value& content) {
    std::string out("XF\1\0", 4);
    append_number(out, message.root->size, 4);
    append_number(out, type, 8);
    return out + pack(message, type, content).substr(HEADER, message.root->size);
}

// ---------------------------------------------------------------- the hello

struct Hello {
    struct Known {
        std::string name;
        u64 fingerprint;
        std::vector<u64> added;  // the hashes of the added fields, ascending
    };
    u32 format = 1;              // the version of the message format
    std::vector<Known> messages;
};

// The hashes of the fields that an evolved record has and its first version has not, wherever it is in the message.
inline std::vector<u64> added_fields(const Message& message) {
    std::vector<u64> hashes;
    const auto walk = [&](const auto& self, const Type& t, const Description& way) -> void {
        if (t.key) {
            self(self, *t.key, way);
        }
        if (t.element) {
            Description to_element = way;
            if (t.key) {
                to_element.number(0, 1);
            }
            self(self, *t.element, to_element);
        }
        const std::vector<Field>& old = first_version(t).fields;
        for (const Field& field : t.fields) {
            Description to_field = way;
            to_field.field(field);
            const auto same = [&](const Field& f) { return f.name == field.name; };
            if (field.type->kind != Kind::spare && std::none_of(old.begin(), old.end(), same)) {
                Description added = to_field;
                added.detail(*field.type);
                hashes.push_back(added.hash());
            }
            self(self, *field.type, to_field);
        }
    };
    walk(walk, *message.root, {});
    std::sort(hashes.begin(), hashes.end());
    return hashes;
}

inline Hello hello_of(const std::vector<Message>& messages) {
    Hello hello;
    for (const Message& message : messages) {
        hello.messages.push_back({message.name, fingerprint(message), added_fields(message)});
    }
    return hello;
}

inline std::string write_hello(const Hello& hello) {
    std::string out("XH\1", 3);
    append_number(out, hello.format, 1);
    append_number(out, hello.messages.size(), 4);
    for (const Hello::Known& message : hello.messages) {
        append_number(out, message.name.size(), 1);
        out += message.name;
        append_number(out, message.fingerprint, 8);
        append_number(out, message.added.size(), 4);
        for (const u64 hash : message.added) {
            append_number(out, hash, 8);
        }
    }
    return out;
}

// Nothing if the bytes are no hello [H1].
inline std::optional<Hello> read_hello(std::string_view bytes) {
    std::size_t at = 0;
    bool ok = true;
    const auto next = [&](u32 size) -> u64 {
        ok = ok && bytes.size() - at >= size;
        if (!ok) {
            return 0;
        }
        at += size;
        return number_at(bytes, at - size, size);
    };
    Hello hello;
    ok = next(1) == 'X' && next(1) == 'H' && next(1) == 1 && ok;
    hello.format = static_cast<u32>(next(1));
    for (u64 count = next(4); ok && count != 0; --count) {
        Hello::Known message{};
        const u64 length = next(1);
        ok = ok && length != 0;
        for (u64 i = 0; ok && i != length; ++i) {
            const u64 c = next(1);
            ok = ok && c > ' ' && c < 0x7f;
            message.name += static_cast<char>(c);
        }
        message.fingerprint = next(8);
        for (u64 fields = next(4); ok && fields != 0; --fields) {
            const u64 hash = next(8);
            ok = ok && (message.added.empty() || hash > message.added.back());
            message.added.push_back(hash);
        }
        hello.messages.push_back(std::move(message));
    }
    return ok && at == bytes.size() ? std::optional(std::move(hello)) : std::nullopt;
}

// Can both ends exchange each message that both know [H2]?
inline bool can_exchange(const Hello& a, const Hello& b) {
    for (const Hello::Known& x : a.messages) {
        for (const Hello::Known& y : b.messages) {
            const auto has = [](const std::vector<u64>& all, const std::vector<u64>& some) {
                return std::includes(all.begin(), all.end(), some.begin(), some.end());
            };
            if (x.name == y.name && (a.format != b.format || x.fingerprint != y.fingerprint ||
                                     (!has(x.added, y.added) && !has(y.added, x.added)))) {
                return false;
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------- deltas

// The receiver of a stream of frames, with the image that they change.
class DeltaReader {
public:
    enum class Answer { ok, damaged, wrong_type, need_whole };

    DeltaReader(const Message& message, u64 type) : mType(type), mLeast(HEADER + round_up(message.root->size, 8)) {}

    const std::string& image() const { return mImage; }
    // How often each of the masks was used that also say which bytes are inverted.
    using Uses = std::array<u64, 5>;
    const Uses& inverting() const { return mInverting; }

    // Nothing changes unless the answer is ok.
    Answer apply(std::string_view frame) {
        mFrame = frame;
        mAt = 0;
        mOk = true;
        const u64 mark = take(2), version = take(1), flags = take(1), stream = take(8), number = take_number();
        if (!mOk) {
            return Answer::damaged;
        }
        const bool whole = flags & WHOLE, size = flags & SIZE, blocks = flags & BLOCKS;
        if (mark != (u64{'X'} | u64{'D'} << 8) || version != 1 || flags > 15) {
            return Answer::wrong_type;                                                         // [D1]
        }
        const u64 type = whole ? take(8) : mType;
        if (!mOk || (whole && !size)) {
            return Answer::damaged;                                                            // [D1]
        }
        if (type != mType) {
            return Answer::wrong_type;                                                         // [D1]
        }
        if (!whole && (!mStarted || stream != mStream || number != mNext)) {
            return Answer::need_whole;
        }
        std::string image = whole ? std::string() : mImage;
        if (size) {
            const u64 used = take_number() * 8;
            if (!mOk || used < mLeast || used > MAX_USED) {
                return Answer::damaged;                                                        // [D2]
            }
            image.resize(static_cast<std::size_t>(used));
            image[0] = 'X';
            image[1] = 'B';
            image[2] = 1;
            image[3] = flags & CLEAN ? 1 : 0;
            write(image, 4, used, 4);
            write(image, 8, mType, 8);
        }
        const Uses inverting = mInverting;
        if ((blocks && !read_blocks(image)) || !mOk || mAt != frame.size()) {                  // [D4]
            mInverting = inverting;
            return Answer::damaged;
        }
        mImage = std::move(image);
        if (whole || size || blocks) {
            mStarted = true;
            mStream = stream;
            mNext = (number + 1) & 0xffff'ffff;
        }
        return Answer::ok;
    }

private:
    static constexpr u64 WHOLE = 1, SIZE = 2, BLOCKS = 4, CLEAN = 8;
    static constexpr u32 WORD = 8, WORDS = 8, BLOCK = 64;

    u64 take(u32 bytes) {
        mOk = mOk && mFrame.size() - mAt >= bytes;
        if (!mOk) {
            return 0;
        }
        mAt += bytes;
        return number_at(mFrame, mAt - bytes, bytes);
    }
    u64 take_number() {
        u64 value = 0;
        for (u32 i = 0; i != 5; ++i) {
            const u64 byte = take(1);
            value |= (byte & 127) << 7 * i;
            if (byte < 128) {
                mOk = mOk && value <= 0xffff'ffff;
                return value;
            }
        }
        mOk = false;
        return 0;
    }

    bool read_blocks(std::string& image) {
        u64 block = 0;
        for (bool more = true; more; ++block) {
            const u64 number = take_number();
            more = number & 1;
            block += number >> 1;
            const u64 words = take(1);
            if (!mOk || block * BLOCK >= image.size()) {                                       // [D3]
                return false;
            }
            const std::size_t start = static_cast<std::size_t>(block * BLOCK);
            if (words == 0) {
                if (block == 0 || image.size() - start < BLOCK || mFrame.size() - mAt < BLOCK) {
                    return false;
                }
                mFrame.copy(&image[start], BLOCK, mAt);
                mAt += BLOCK;
                continue;
            }
            if (block == 0 && (words & 3) != 0) {
                return false;
            }
            std::array<u64, WORDS> masks{};
            for (u32 i = 0; i != WORDS; ++i) {
                if (words >> i & 1) {
                    masks[i] = take(1);
                    if (!mOk || start + (i + 1) * WORD > image.size()) {
                        return false;
                    }
                }
            }
            for (u32 i = 0; i != WORDS; ++i) {
                read_word(image, start + i * WORD, masks[i]);
            }
        }
        return mOk;
    }

    void read_word(std::string& image, std::size_t at, u64 mask) {
        static constexpr u64 INVERTING[][3] = {{0x81, 0x03, 0xfc}, {0x83, 0x07, 0xf8}, {0x90, 0x30, 0xc0}, {0x91, 0x31, 0xc0},
                                               {0x82, 0x30, 0x0f}};
        u64 follow = mask, invert = 0;
        for (std::size_t i = 0; i != std::size(INVERTING); ++i) {
            if (mask == INVERTING[i][0]) {
                follow = INVERTING[i][1];
                invert = INVERTING[i][2];
                ++mInverting[i];
            }
        }
        for (u32 k = 0; k != WORD; ++k) {
            if (follow >> k & 1) {
                image[at + k] = static_cast<char>(take(1));
            } else if (invert >> k & 1) {
                image[at + k] = static_cast<char>(~image[at + k]);
            }
        }
    }

    u64 mType, mLeast;
    std::string mImage;
    bool mStarted = false;
    u64 mStream = 0, mNext = 0;
    Uses mInverting{};

    std::string_view mFrame;  // while a frame is read
    std::size_t mAt = 0;
    bool mOk = true;
};

}  // namespace checker
