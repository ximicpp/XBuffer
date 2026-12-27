// Random operations on a message and on the same data in std containers. Every few of them the message is sent, packed or
// received, and both are compared. Run it with ASan and UBSan.
//
//   g++ -std=c++20 -g -fsanitize=address,undefined [-DMIM_SLOTS [-DMIM_SPLICE]] test.cpp
#include "message.hpp"

#include <cstdio>
#include <map>
#include <random>
#include <vector>

struct Part {
    std::uint32_t id;
    mim::Text name;
};
struct Unit {
    std::uint64_t id;
    mim::Text name;
    mim::List<std::uint32_t> numbers;
    mim::List<Part> parts;
};
struct Root {
    std::uint64_t id;
    mim::Text title;
    mim::List<Unit> units;
    mim::Map<std::uint32_t, Unit> bag;
};
MIM_RECORD(Part, name)
MIM_RECORD(Unit, name, numbers, parts)
MIM_RECORD(Root, title, units, bag)

struct PlainUnit {
    std::uint64_t id = 0;
    std::string name;
    std::vector<std::uint32_t> numbers;
    std::vector<std::pair<std::uint32_t, std::string>> parts;
};
struct Plain {
    std::uint64_t id = 0;
    std::string title;
    std::vector<PlainUnit> units;
    std::map<std::uint32_t, PlainUnit> bag;
};

#define NEED(x)                                                \
    do {                                                       \
        if (!(x)) {                                            \
            std::printf("line %d: %s\n", __LINE__, #x);        \
            std::exit(1);                                      \
        }                                                      \
    } while (0)

using Message = mim::Message<Root>;

void same(const Message& m, const Unit& u, const PlainUnit& p) {
    NEED(u.id == p.id && m[u.name] == p.name && m[u.numbers].size() == p.numbers.size());
    NEED(std::equal(p.numbers.begin(), p.numbers.end(), m[u.numbers].begin()));
    NEED(m[u.parts].size() == p.parts.size());
    for (std::size_t i = 0; i != p.parts.size(); ++i) {
        NEED(m[u.parts][i].id == p.parts[i].first && m[m[u.parts][i].name] == p.parts[i].second);
    }
}
void same(const Message& m, const Plain& p) {
    const Root& r = m.root();
    NEED(r.id == p.id && m[r.title] == p.title && m[r.units].size() == p.units.size() && m[r.bag].size() == p.bag.size());
    for (std::size_t i = 0; i != p.units.size(); ++i) {
        same(m, m[r.units][i], p.units[i]);
    }
    std::size_t i = 0;
    for (const auto& [key, unit] : p.bag) {
        NEED(m[r.bag][i].first == key);
        same(m, m[r.bag][i++].second, unit);
    }
}

int main(int argc, char** argv) {
    const int steps = argc > 1 ? std::atoi(argv[1]) : 100000;
    std::size_t rejected = 0, sent = 0;
    for (std::uint32_t seed = 0; seed != 4; ++seed) {
        std::mt19937 random(seed);
        const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
        const auto text = [&] { return std::string(below(below(4) == 0 ? 600 : 24), static_cast<char>('a' + below(26))); };
        Message m, other;
        Plain p;
        std::string bytes;
        for (int step = 0; step != steps; ++step) {
            Root* r = &m.root();
            // One unit of the list or of the bag, looked up again after every change, as the strictest prototype needs it.
            const bool bag = below(2) != 0;
            const std::size_t count = bag ? p.bag.size() : p.units.size();
            const std::uint32_t at = count == 0 ? 0 : below(static_cast<std::uint32_t>(count));
            const auto unit = [&]() -> Unit& { return bag ? m[m.root().bag][at].second : m[m.root().units][at]; };
            PlainUnit* const q = count == 0 ? nullptr : bag ? &std::next(p.bag.begin(), at)->second : &p.units[at];
            switch (below(16)) {
            case 0: r->id = p.id = random(); break;
            case 1: p.title = text(), m.set(r->title, p.title); break;
            case 2: case 3:
                if (bag) {
                    const std::uint32_t key = below(60);
                    p.bag[key].id = step, m.entry(r->bag, key).id = step;
                } else if (p.units.size() < 60) {
                    const std::uint32_t i = below(static_cast<std::uint32_t>(p.units.size()) + 1);
                    p.units.insert(p.units.begin() + i, PlainUnit{})->id = step, m.insert(r->units, i).id = step;
                }
                break;
            case 4:
                if (q && bag) {
                    const std::uint32_t key = std::next(p.bag.begin(), at)->first;
                    p.bag.erase(key), m.erase_key(r->bag, key);
                } else if (q) {
                    p.units.erase(p.units.begin() + at), m.erase(r->units, at);
                }
                break;
            case 5: case 6: case 7:
                if (q) q->name = text(), m.set(unit().name, q->name);
                break;
            case 8: case 9:
                if (q && q->numbers.size() < 300) {
                    for (std::uint32_t n = below(20); n != 0; --n) {
                        q->numbers.push_back(n), m.add(unit().numbers, n);
                    }
                }
                break;
            case 10:
                if (q && !q->numbers.empty()) q->numbers.pop_back(), m.pop(unit().numbers);
                break;
            case 11:
                if (q && below(4) == 0) q->numbers.clear(), m.clear(unit().numbers);
                else if (q && below(4) == 0) q->parts.clear(), m.clear(unit().parts);
                break;
            case 12: case 13:
                if (q && q->parts.size() < 20) {
                    q->parts.push_back({static_cast<std::uint32_t>(step), text()});
                    m.add(unit().parts).id = static_cast<std::uint32_t>(step);
                    m.set(m[unit().parts].back().name, q->parts.back().second);
                }
                break;
            case 14:
                if (q && !q->parts.empty()) {
                    const std::uint32_t i = below(static_cast<std::uint32_t>(q->parts.size()));
                    q->parts.erase(q->parts.begin() + i), m.erase(unit().parts, i);
                }
                break;
            default:
                if (below(200) == 0) {
                    p = {}, m.clear();
                }
            }
            if (below(16) != 0) {
                continue;
            }
            same(m, p);
            ++sent;
            switch (below(3)) {
            case 0:
                m.send(bytes);
                NEED(other.load(bytes));
                break;
            case 1: {
                m.pack(bytes);
                NEED(other.load_checked(bytes));
                same(other, p);
                // Damaged ones must be refused, or accepted as some other content; reading them must be safe.
                std::string bad = bytes;
                bad[below(static_cast<std::uint32_t>(bad.size()))] ^= static_cast<char>(1 << below(8));
                Message third;
                if (!third.load_checked(std::string(bad))) {
                    ++rejected;
                } else {
                    std::string again;
                    third.pack(again);
                }
                break;
            }
            default: static_cast<void>(m.bytes()); same(m, p); continue;
            }
            same(other, p);
            if (below(2) != 0) {
                NEED(m.load(bytes));
                same(m, p);
            }
        }
    }
    std::printf("ok: %zu messages, %zu damaged ones refused\n", sent, rejected);
}
