// Writes images that follow the rules of docs/FORMAT.md but look unlike those of the library: blocks in any order with
// dead ones between them, any capacity, short strings in blocks, values of maps in any order with holes between them, and
// anything in the bytes about which the format says nothing. A trusted receiver has to take them all. Like checker.hpp it
// shares no code with the library.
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
    // `clean`: with the flag CLEAN, so the bytes that say nothing are 0.
    AnyImage(const Message& message, u64 type, Random& random, bool clean)
        : mMessage(message), mFingerprint(type), mRandom(random), mClean(clean) {}

    std::string write(const Value& content) {
        mBlocks.clear();
        const Type& root = *mMessage.root;
        add(root.size);
        put(root, 0, 0, content);
        std::size_t dead = 0;
        for (u64 n = mRandom() % 8; n != 0; --n) {
            const std::size_t block = add(static_cast<std::size_t>(8 * (1 + mRandom() % (mRandom() % 4 == 0 ? 200 : 6))));
            for (std::size_t i = 0; i != 8; ++i) {
                mBlocks[block].bytes[i] = static_cast<char>(mRandom());   // of these CLEAN says nothing
            }
            dead += often() ? mBlocks[block].bytes.size() : 0;   // the sender does not know of all [F1]
        }
        return join(dead);
    }

private:
    struct Link {
        std::size_t at;     // of the handle in its block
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
    void set(std::size_t block, std::size_t at, u64 value, u32 bytes) { checker::write(mBlocks[block].bytes, at, value, bytes); }

    // `at` in this block becomes the value.
    void put(const Type& t, std::size_t block, std::size_t at, const Value& v) {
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
            case Kind::optional:   // the bytes of a value that is not there can be anything
                set(block, at + t.element->size, !v.parts.empty(), t.element->align);
                if (v.parts.empty()) {
                    no_handles(*t.element, block, at);
                } else {
                    put(*t.element, block, at, v.parts[0]);
                }
                break;
            case Kind::string:
                put_string(block, at, v.bytes);
                break;
            case Kind::vector:
                put_list(t, block, at, v.parts);
                break;
            case Kind::map:
                put_map(t, block, at, v.parts);
                break;
            default:
                v.bytes.copy(&mBlocks[block].bytes[at], t.size);
        }
    }
    void no_handles(const Type& t, std::size_t block, std::size_t at) {
        if (t.kind == Kind::string || t.kind == Kind::vector || t.kind == Kind::map) {
            set(block, at, 0, HANDLE);
        }
        for (const Field& f : t.fields) {
            no_handles(*f.type, block, at + f.offset);
        }
        for (u32 i = 0; (t.kind == Kind::array || t.kind == Kind::optional) && i != t.count; ++i) {
            no_handles(*t.element, block, at + i * t.element->size);
        }
    }

    // The block of a container, and the link to it. An empty one has no block or a roomy one [B3].
    struct Place {
        std::size_t block, first, capacity;
        bool roomy;
    };
    bool in_block(std::size_t block, std::size_t at, const Type& t, std::size_t size, bool roomy, Place& place) {
        place.roomy = roomy;
        if (size == 0 && !place.roomy) {
            set(block, at, 0, HANDLE);
            return false;
        }
        place.first = place.roomy ? ROOM : 0;
        place.capacity = size;
        if (place.roomy) {
            const std::size_t more = mRandom() % 8;
            place.capacity = t.kind == Kind::string ? static_cast<std::size_t>(round_up(size + more * 6, 8)) : size + more;
            place.capacity = std::max<std::size_t>(place.capacity, t.kind == Kind::string ? 8 : 1);
        }
        place.block = add(place.first + static_cast<std::size_t>(Arrays(t, place.capacity, place.roomy).end));
        if (place.roomy) {
            set(place.block, 0, place.capacity, 4);
            set(place.block, 4, 0, 4);
        }
        mBlocks[block].links.push_back({at, place.block, place.first, place.roomy ? State::roomy : State::exact, size});
        return true;
    }

    void put_string(std::size_t block, std::size_t at, const std::string& text, bool key = false) {
        if (!text.empty() && text.size() <= LENGTH_IN_PLACE && (key || often())) {
            set(block, at, 0, HANDLE);
            write_in_place(mBlocks[block].bytes, at, text);
            return;
        }
        Place place;
        if (in_block(block, at, STRING, text.size(), !key && often(), place)) {
            text.copy(&mBlocks[place.block].bytes[place.first], text.size());
        }
    }
    void put_list(const Type& t, std::size_t block, std::size_t at, const std::vector<Value>& elements) {
        Place place;
        if (in_block(block, at, t, elements.size(), often(), place)) {
            for (std::size_t i = 0; i != elements.size(); ++i) {
                put(*t.element, place.block, place.first + i * t.element->size, elements[i]);
            }
        }
    }
    void put_map(const Type& t, std::size_t block, std::size_t at, const std::vector<Value>& entries) {
        Place place;
        if (!in_block(block, at, t, entries.size(), often(), place)) {
            return;
        }
        const Arrays arrays(t, place.capacity, place.roomy);
        const std::size_t values = place.first + static_cast<std::size_t>(arrays.values);
        const std::size_t places = place.first + static_cast<std::size_t>(arrays.places);
        const std::size_t stride = t.element->size;
        for (std::size_t i = places; i != values; ++i) {
            mBlocks[place.block].bytes[i] = static_cast<char>(mRandom());   // of these CLEAN says nothing
        }
        std::vector<std::size_t> slots(entries.size());
        if (arrays.has_places && often()) {
            slots.resize(entries.size() + (often() ? mRandom() % (place.capacity - entries.size() + 1) : 0));
            std::iota(slots.begin(), slots.end(), std::size_t{0});
            std::shuffle(slots.begin(), slots.end(), mRandom);
            u64 free = 1;
            for (std::size_t i = entries.size(); i != slots.size(); ++i) {   // these are holes
                set(place.block, values + slots[i] * stride, free, 4);
                free = hole(slots[i]);
            }
            set(place.block, 4, free, 4);
            for (std::size_t i = 0; i != entries.size(); ++i) {
                set(place.block, places + i * PLACE, slots[i] * stride, PLACE);
            }
        } else {
            std::iota(slots.begin(), slots.end(), std::size_t{0});
        }
        for (std::size_t i = 0; i != entries.size(); ++i) {
            const std::size_t key = place.first + i * t.key->size;
            if (t.key->kind == Kind::string) {
                put_string(place.block, key, entries[i].parts[0].bytes, true);   // [P4]
            } else {
                put(*t.key, place.block, key, entries[i].parts[0]);
            }
            put(*t.element, place.block, values + slots[i] * stride, entries[i].parts[1]);
        }
    }

    std::string join(std::size_t dead) {
        std::vector<std::size_t> order(mBlocks.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::shuffle(order.begin() + 1, order.end(), mRandom);   // the first one is the root
        std::string out(HEADER, '\0');
        for (const std::size_t block : order) {
            mBlocks[block].place = out.size();
            out += mBlocks[block].bytes;
        }
        for (const Part& part : mBlocks) {
            for (const Link& link : part.links) {
                write_handle(out, part.place + link.at, link.state, mBlocks[link.block].place + link.first, link.size);
            }
        }
        write_header(out, mFingerprint, mClean, dead);
        return out;
    }

    inline static const Type STRING{Kind::string, HANDLE, HANDLE_ALIGN};

    const Message& mMessage;
    u64 mFingerprint;
    Random& mRandom;
    bool mClean;
    std::vector<Part> mBlocks;
};

}  // namespace checker
