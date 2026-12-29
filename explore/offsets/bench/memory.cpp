// The two scenarios of bench/core/memory.cpp: what many objects take from the system. After every change the program asks for
// the bytes of the message, as at the end of an edit() there.
#define BENCH_OWN_MAIN 1
#include "characters.hpp"

#include <fstream>

namespace proto {
struct Unit {
    std::uint32_t id;
    std::int32_t hp;
    off::Text name;
};
struct Small {
    std::uint64_t id;
    off::Text name;
    off::List<Unit> units;
    off::Map<std::uint32_t, std::uint32_t> bag;
    off::List<float> attributes;
};
}  // namespace proto
OFF_RECORD(proto::Unit, id, hp, name)
OFF_RECORD(proto::Small, id, name, units, bag, attributes)

namespace {

using bench::need;
using namespace proto;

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

template <class T>
class Crowd {
public:
    Crowd(std::size_t count, const std::string& message) : mBefore(memory()) {
        mObjects.reserve(count);
        for (std::size_t i = 0; i != count; ++i) {
            need(receive(mObjects.emplace_back(), message), "load");
        }
    }
    void report(const char* step) {
        const double process = memory() - mBefore;
        double image = 0, packed = 0;
        std::size_t seen = 0;
        std::string out;
        for (std::size_t i = 0; i < mObjects.size(); i += 16, ++seen) {
            image += static_cast<double>(mObjects[i].size_bytes());
            mObjects[i].pack(out);
            packed += static_cast<double>(out.size());
        }
        std::printf("%s %.0f %.0f %.0f\n", step, process / static_cast<double>(mObjects.size()), image / static_cast<double>(seen),
                    packed / static_cast<double>(seen));
    }
    std::vector<off::Message<T>>& objects() { return mObjects; }

private:
    static double memory() { return status("VmRSS:") + status("VmPTE:"); }

    double mBefore;
    std::vector<off::Message<T>> mObjects;
};

void grow(std::size_t count) {
    std::string message;
    {
        Flat object;
        fill(object, cc24::make_character(), true);
        object.pack(message);
    }
    Crowd<Character> crowd(count, message);
    crowd.report("grow.received");
    for (int round = 0; round != 8; ++round) {
        for (Flat& m : crowd.objects()) {
            m[m->path].emplace_back();
            m[m->attributes].push_back(1.0f);
            static_cast<void>(m.bytes());
        }
    }
    crowd.report("grow.grown");
}

void edits(std::size_t count) {
    constexpr std::uint32_t UNITS = 20;
    std::mt19937_64 random(3);
    std::vector<std::string> names(256);
    for (std::string& name : names) {
        name.assign(4 + random() % 24, static_cast<char>('a' + random() % 26));
    }
    std::string message;
    {
        off::Message<Small> m;
        m->id = 1;
        m[m->name] = "a name of a player";
        for (std::uint32_t i = 0; i != UNITS; ++i) {
            Unit& unit = m[m->units].emplace_back();
            unit.id = i;
            m[unit.name] = names[i];
            m[m->bag][i * 3] = i;
        }
        m.pack(message);
    }
    Crowd<Small> crowd(count, message);
    crowd.report("edits.received");
    for (std::size_t n = count * 50; n != 0; --n) {
        const std::uint64_t drawn = random();
        const auto x = static_cast<std::uint32_t>(drawn >> 32);
        off::Message<Small>& m = crowd.objects()[drawn % count];
        const auto units = m[m->units];
        const auto bag = m[m->bag];
        const std::uint32_t at = x >> 4;
        switch (x % 8) {
        case 0:
            if (units.size() < 2 * UNITS) {
                Unit& unit = units.emplace_back();
                unit.id = x;
                m[unit.name] = names[x >> 8 & 255];
            }
            break;
        case 1:
            if (units.size() > UNITS / 2) {
                units.pop_back();
            }
            break;
        case 2:
        case 3: bag[at & 255] = x; break;
        case 4:
            if (bag.size() > 4) {
                auto entry = bag.begin();
                for (std::size_t i = at % bag.size(); i != 0; --i) {
                    ++entry;
                }
                bag.erase((*entry).key);
            }
            break;
        case 5: m[units[at % units.size()].name] = names[x >> 16 & 255]; break;
        case 6:
            if (m[m->attributes].size() < 64) {
                m[m->attributes].push_back(1.0f);
            } else {
                m[m->attributes].clear();
            }
            break;
        default: units[at % units.size()].hp += 1;
        }
        static_cast<void>(m.bytes());
    }
    crowd.report("edits.after");
}

}  // namespace

int main(int argc, char** argv) {
    const std::string scenario = argc > 1 ? argv[1] : "";
    if (scenario == "grow") {
        grow(60000);
    } else {
        edits(40000);
    }
}
