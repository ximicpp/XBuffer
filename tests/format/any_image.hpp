// Writes images that follow the rules of docs/rewrite/FORMAT.md but look unlike those of the library: blocks in any order with
// free ones between them, any capacity, short strings in blocks, entries of maps in any order, and anything in the bytes about
// which the format says nothing. A trusted receiver has to take them all. Like checker.hpp it shares no code with the library.
#pragma once

#include "checker.hpp"
#include "random_messages.hpp"

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace checker {

class AnyImage {
public:
    // `clean`: with the flag CLEAN, so all bytes that say nothing are 0.
    AnyImage(const Message& message, u64 type, Random& random, bool clean)
        : mMessage(message), mFingerprint(type), mRandom(random), mClean(clean) {}

    std::string write(const Value& content) {
        mBlocks.clear();
        const Type& root = *mMessage.root;
        add(static_cast<u32>(round_up(root.size, 8)));
        put(root, 0, 0, content);
        const std::size_t used = mBlocks.size();
        for (u64 n = mRandom() % 8; n != 0; --n) {
            add(static_cast<u32>(8 * (1 + (mRandom() % 4 == 0 ? mRandom() % 200 : mRandom() % 6))));
        }
        return join(used);
    }

private:
    struct Link {
        std::size_t at;     // of the head in its block
        std::size_t block;
        std::size_t first;  // of the first element in the other block
        State state;
        std::size_t size;
    };
    struct Part {
        std::string bytes;
        std::vector<Link> links;
        std::size_t place = 0;
    };

    bool often() { return mRandom() % 2 != 0; }
    std::size_t add(std::size_t bytes) {
        Part part;
        part.bytes.resize(static_cast<std::size_t>(round_up(bytes, 8)));
        for (char& c : part.bytes) {
            c = mClean ? '\0' : static_cast<char>(mRandom());
        }
        mBlocks.push_back(std::move(part));
        return mBlocks.size() - 1;
    }

    // `at` in this block becomes the value.
    void put(const Type& t, std::size_t block, std::size_t at, const Value& v) {
        const auto zero = [&](std::size_t from, std::size_t bytes) {
            std::fill_n(mBlocks[block].bytes.begin() + static_cast<std::ptrdiff_t>(from), bytes, '\0');
        };
        switch (t.kind) {
            case Kind::record:
                for (std::size_t i = 0; i != t.fields.size(); ++i) {
                    put(*t.fields[i].type, block, at + t.fields[i].offset, v.parts[i]);
                }
                break;
            case Kind::array:
                for (u32 i = 0; i != t.count; ++i) {
                    put(*t.element, block, at + i * t.element->size, v.parts[i]);
                }
                break;
            case Kind::optional:
                zero(at, t.size);
                if (!v.parts.empty()) {
                    mBlocks[block].bytes[at + t.element->size] = 1;
                    put(*t.element, block, at, v.parts[0]);
                }
                break;
            case Kind::string:
                zero(at, HEAD);
                put_string(block, at, v.bytes);
                break;
            case Kind::vector:
            case Kind::map:
                zero(at, HEAD);
                put_elements(t, block, at, v.parts);
                break;
            default:
                v.bytes.copy(&mBlocks[block].bytes[at], t.size);
        }
    }
    void put_string(std::size_t block, std::size_t at, const std::string& text) {
        if (text.size() <= INLINE_LENGTH && often()) {
            if (!text.empty()) {
                write_inline_string(mBlocks[block].bytes, at, text);
            }
            return;
        }
        const bool roomy = often();
        const std::size_t capacity = static_cast<std::size_t>(round_up(text.size() + 1, 8)) + (roomy ? 8 * (mRandom() % 6) : 0);
        const std::size_t first = roomy ? ROOM : 0;
        const std::size_t to = add(first + capacity);
        std::string& bytes = mBlocks[to].bytes;
        if (roomy) {
            checker::write(bytes, 0, capacity, 4);
            checker::write(bytes, 4, 0, 4);
        }
        text.copy(&bytes[first], text.size());
        bytes[first + text.size()] = '\0';
        mBlocks[block].links.push_back({at, to, first, roomy ? State::roomy : State::exact, text.size()});
    }
    void put_elements(const Type& t, std::size_t block, std::size_t at, const std::vector<Value>& elements) {
        const bool roomy = often();
        if (elements.empty() && !roomy) {
            return;
        }
        const Type& element = t.entry ? *t.entry : *t.element;
        const std::size_t capacity = elements.size() + (roomy ? mRandom() % 8 : 0);
        const std::size_t sign = t.key && roomy && often() ? sign_size(t) : 0;
        const std::size_t front = static_cast<std::size_t>(round_up(capacity * sign, 8));
        const std::size_t first = front + (roomy ? ROOM : 0);
        const std::size_t to = add(first + capacity * element.size);
        std::vector<std::size_t> places(elements.size());
        std::iota(places.begin(), places.end(), std::size_t{0});
        const bool in_use = front != 0 && often();
        if (in_use) {
            std::shuffle(places.begin(), places.end(), mRandom);
        }
        if (roomy) {
            checker::write(mBlocks[to].bytes, front, capacity, 4);
            checker::write(mBlocks[to].bytes, front + 4, front + in_use, 4);
        }
        for (std::size_t i = 0; i != elements.size(); ++i) {
            const std::size_t place = first + places[i] * element.size;
            if (t.key) {   // between and behind the two parts of an entry there are zeros
                std::fill_n(mBlocks[to].bytes.begin() + static_cast<std::ptrdiff_t>(place), element.size, '\0');
            }
            put(element, to, place, elements[i]);
            if (in_use) {
                std::string copy = elements[i].parts[0].bytes;
                if (t.key->kind != Kind::string) {
                    copy = mBlocks[to].bytes.substr(place, t.key->size);
                }
                copy.resize(sign - PLACE);
                const std::size_t post = front - (i + 1) * sign;
                copy.copy(&mBlocks[to].bytes[post], copy.size());
                checker::write(mBlocks[to].bytes, post + copy.size(), places[i] * element.size, PLACE);
            }
        }
        mBlocks[block].links.push_back({at, to, first, roomy ? State::roomy : State::exact, elements.size()});
    }

    // The blocks from `used` on are free.
    std::string join(std::size_t used) {
        std::vector<std::size_t> order(mBlocks.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::shuffle(order.begin() + 1, order.end(), mRandom);
        std::string out(HEADER, '\0');
        for (const std::size_t block : order) {
            mBlocks[block].place = out.size();
            out += mBlocks[block].bytes;
        }
        for (const Part& part : mBlocks) {
            for (const Link& link : part.links) {
                const std::size_t head = part.place + link.at;
                const u64 distance = u64{mBlocks[link.block].place + link.first} - u64{head};
                checker::write(out, head, distance | static_cast<u64>(link.state), 8);
                checker::write(out, head + 8, link.size, 4);
            }
        }
        out[0] = 'X';
        out[1] = 'B';
        out[2] = 1;
        out[3] = mClean ? 1 : 0;
        checker::write(out, 4, out.size(), 4);
        checker::write(out, 8, mFingerprint, 8);
        chain(out, used);
        return out;
    }
    // Some of the free blocks stand in chains.
    void chain(std::string& out, std::size_t used) {
        std::vector<std::vector<std::size_t>> chains(64);
        std::size_t dead = 0;
        for (std::size_t i = used; i != mBlocks.size(); ++i) {
            const std::size_t bytes = mBlocks[i].bytes.size();
            dead += bytes;
            if (bytes <= 512 && mRandom() % 4 != 0) {
                chains[bytes / 8 - 1].push_back(mBlocks[i].place / 8);
            }
        }
        checker::write(out, 16, dead, 4);
        u64 larger = 0;
        for (std::size_t size = 64; size-- != 0;) {
            const std::vector<std::size_t>& chain = chains[size];
            for (std::size_t i = 0; i != chain.size(); ++i) {
                const u64 next = i + 1 != chain.size() ? chain[i + 1] : 0;
                checker::write(out, chain[i] * 8, i == 0 ? next | larger << 28 | u64{size} << 56 : next, 8);
            }
            larger = chain.empty() ? larger : chain[0];
        }
        checker::write(out, 20, larger, 4);
    }

    const Message& mMessage;
    u64 mFingerprint;
    Random& mRandom;
    bool mClean;
    std::vector<Part> mBlocks;
};

}  // namespace checker
