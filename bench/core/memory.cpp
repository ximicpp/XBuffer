// What many objects take from the system: a process that holds nothing else, before and after, by /proc/self/status.
//
//   memory grow [OBJECTS]     60,000 simple characters received, then all of them grow for the first time
//   memory edits [OBJECTS]    40,000 small objects received, then 50 random changes for each: names, records, keys, lists
//
// Prints for every step: name, bytes per object in the process, the part of that in page tables, bytes of the image, bytes
// packed. cost.py runs it for both libraries.
#define BENCH_OWN_MAIN 1
#include "frame.hpp"

#include "characters.hpp"

#include <fstream>

namespace model {
struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    xbuffer::XString name;
};
struct Small {
    std::uint64_t id;
    xbuffer::XString name;
    xbuffer::XVector<Unit> units;
    xbuffer::XMap<std::uint32_t, std::uint32_t> bag;
    xbuffer::XVector<float> attributes;
};
}  // namespace model

XBUFFER_RECORD(model::Unit, id, hp, name)
XBUFFER_RECORD(model::Small, id, name, units, bag, attributes)
BENCH_MESSAGE(model::Small, "bench.Small")

namespace {

using bench::need;
using bench::Object;

double status(const char* name) {
    std::ifstream file("/proc/self/status");
    for (std::string word; file >> word;) {
        if (word == name) {
            double kilobytes = 0;
            file >> kilobytes;
            return kilobytes * 1024;
        }
    }
    bench::fail("/proc/self/status");
}

// The objects of one scenario. They come one after the other from the same message, so that nothing else is on the heap.
template <class Message>
class Crowd {
public:
    Crowd(std::size_t count, const std::string& message) : mBefore(memory()), mTablesBefore(status("VmPTE:")) {
        mObjects.reserve(count);
        for (std::size_t i = 0; i != count; ++i) {
            need(mObjects.emplace_back().load(message), "load");
        }
    }
    void report(const char* step) {
        const double process = memory() - mBefore, tables = status("VmPTE:") - mTablesBefore;
        double image = 0, packed = 0;
        std::size_t seen = 0;
        std::string out;
        for (std::size_t i = 0; i < mObjects.size(); i += 16, ++seen) {
            image += static_cast<double>(mObjects[i].image_bytes());
            mObjects[i].pack(out);
            packed += static_cast<double>(out.size());
        }
        const auto count = static_cast<double>(mObjects.size());
        std::printf("%s %.0f %.5f %.0f %.0f\n", step, process / count, tables / process, image / static_cast<double>(seen),
                    packed / static_cast<double>(seen));
    }
    std::vector<Object<Message>>& objects() { return mObjects; }

private:
    static double memory() { return status("VmRSS:") + status("VmPTE:"); }

    double mBefore, mTablesBefore;
    std::vector<Object<Message>> mObjects;
};

void grow(std::size_t count) {
    const cc24::stdm::Character data = cc24::make_character();
    std::string message;
    {
        Object<model::Character> object(256 * 1024);
        object.round([&](auto& m, model::Character& c) { bench::fill(m, c, data, true); });
        object.pack(message);
    }
    Crowd<model::Character> crowd(count, message);
    crowd.report("grow.received");
    for (int round = 0; round != 8; ++round) {
        for (Object<model::Character>& object : crowd.objects()) {
            object.round([](auto& m, model::Character& c) {
                m[c.path].emplace_back();
                m[c.attributes].push_back(1.0f);
            });
        }
    }
    crowd.report("grow.grown");
}

void edits(std::size_t count) {
    using model::Small;
    constexpr std::uint32_t UNITS = 20;
    std::mt19937_64 random(3);
    std::vector<std::string> names(256);
    for (std::string& name : names) {
        name.assign(4 + random() % 24, static_cast<char>('a' + random() % 26));
    }
    std::string message;
    {
        Object<Small> object(64 * 1024);
        object.round([&](auto& m, Small& s) {
            s.id = 1;
            m[s.name] = "a name of a player";
            for (std::uint32_t i = 0; i != UNITS; ++i) {
                model::Unit& unit = m[s.units].emplace_back();
                unit.id = i;
                m[unit.name] = names[i].c_str();
                m[s.bag][i * 3] = i;
            }
        });
        object.pack(message);
    }
    Crowd<Small> crowd(count, message);
    crowd.report("edits.received");
    for (std::size_t n = count * 50; n != 0; --n) {
        const std::uint64_t drawn = random();
        const auto x = static_cast<std::uint32_t>(drawn >> 32);
        crowd.objects()[drawn % count].round([&](auto& m, Small& s) {
            const std::uint32_t units = m[s.units].size(), at = x >> 4;
            switch (x % 8) {
                case 0:
                    if (units < 2 * UNITS) {
                        model::Unit& unit = m[s.units].emplace_back();
                        unit.id = x;
                        m[unit.name] = names[x >> 8 & 255].c_str();
                    }
                    break;
                case 1:
                    if (units > UNITS / 2) {
                        m[s.units].pop_back();
                    }
                    break;
                case 2:
                case 3:
                    m[s.bag][at & 255] = x;
                    break;
                case 4:
                    if (m[s.bag].size() > 4) {
                        m[s.bag].erase((m[s.bag].begin() + at % m[s.bag].size())->first);
                    }
                    break;
                case 5:
                    m[m[s.units][at % units].name] = names[x >> 16 & 255].c_str();
                    break;
                case 6:
                    if (m[s.attributes].size() < 64) {
                        m[s.attributes].push_back(1.0f);
                    } else {
                        m[s.attributes].clear();
                    }
                    break;
                default:
                    m[s.units][at % units].hp += 1;
            }
        });
    }
    crowd.report("edits.after");
}

}  // namespace

int main(int argc, char** argv) {
    const std::string scenario = argc > 1 ? argv[1] : "";
    const std::size_t count = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 0;
    if (scenario == "grow") {
        grow(count != 0 ? count : 60000);
    } else if (scenario == "edits") {
        edits(count != 0 ? count : 40000);
    } else {
        std::fprintf(stderr, "usage: %s grow | edits [OBJECTS]\n", argv[0]);
        return 2;
    }
    return 0;
}
