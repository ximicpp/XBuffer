// Random contents for the types of checker.hpp, and damage for their messages.
#pragma once

#include "checker.hpp"

#include <random>

namespace checker {

using Random = std::mt19937_64;

inline std::string random_text(Random& random) {
    // Around the length that fits into a handle, around multiples of 8, and now and then a long one.
    const std::size_t length = random() % 16 == 0 ? random() % 400 : random() % 26;
    std::string result(length, '\0');
    const char first = "aA0\x80"[random() % 4];
    for (char& c : result) {
        c = static_cast<char>(first + static_cast<char>(random() % 10));
    }
    return result;
}

inline Value random_value(const Type& t, Random& random, u32 most = 6) {
    Value result;
    const auto list = [&](const auto& make) {
        for (u64 n = random() % (most + 1); n != 0; --n) {
            result.parts.push_back(make());
        }
    };
    switch (t.kind) {
        case Kind::record:
            for (const Field& f : t.fields) {
                result.parts.push_back(random_value(*f.type, random, most));
            }
            break;
        case Kind::array:
            for (u32 i = 0; i != t.count; ++i) {
                result.parts.push_back(random_value(*t.element, random, most));
            }
            break;
        case Kind::optional:
            if (random() % 2 != 0) {
                result.parts.push_back(random_value(*t.element, random, most));
            }
            break;
        case Kind::vector:
            list([&] { return random_value(*t.element, random, most); });
            break;
        case Kind::map: {
            list([&] {
                Value entry;
                entry.parts.push_back(random_value(*t.key, random, most));
                entry.parts.push_back(random_value(*t.element, random, most));
                return entry;
            });
            auto& entries = result.parts;
            std::sort(entries.begin(), entries.end(),
                      [&](const Value& a, const Value& b) { return compare_keys(*t.key, a.parts[0], b.parts[0]) < 0; });
            entries.erase(std::unique(entries.begin(), entries.end(),
                                      [](const Value& a, const Value& b) { return a.parts[0] == b.parts[0]; }),
                          entries.end());
            break;
        }
        case Kind::string:
            result.bytes = random_text(random);
            break;
        case Kind::boolean:
            result = number(random() % 2, 1);
            break;
        default:
            result.bytes.resize(t.size);
            for (char& c : result.bytes) {
                c = static_cast<char>(random() % 4 == 0 ? 0xff : random());
            }
    }
    return result;
}

// Changes one to three places, most of them where something can go wrong: handles, bools and keys, rather than numbers.
inline void damage(std::string& message, const std::vector<Spot>& spots, Random& random) {
    if (random() % 32 == 0) {  // another length, which the header knows about
        message.resize(message.size() + 8 * (random() % 5) - std::min<std::size_t>(message.size(), 16), '\0');
        if (message.size() >= 8) {
            write(message, 4, message.size(), 4);
        }
        return;
    }
    for (u64 changes = 1 + random() % 3; changes != 0; --changes) {
        std::size_t at = random() % message.size();
        if (!spots.empty() && random() % 4 != 0) {
            const Spot spot = spots[random() % spots.size()];
            at = spot.at + random() % spot.bytes;
        }
        switch (random() % 5) {
            case 0:
                message[at] = static_cast<char>(message[at] ^ 1 << random() % 8);
                break;
            case 1:
                message[at] = static_cast<char>(random());
                break;
            case 2: {  // an offset or a size that is a little off
                static constexpr int STEPS[] = {-8, -4, -1, 1, 4, 8};
                message[at] = static_cast<char>(message[at] + STEPS[random() % 6]);
                break;
            }
            case 3:
                message[at] = 0;
                break;
            default: {  // a word from another place, such as another handle's
                const std::size_t to = at / 4 * 4, from = random() % (message.size() / 4) * 4;
                message.replace(to, 4, message.substr(from, 4));
            }
        }
    }
}

}  // namespace checker
