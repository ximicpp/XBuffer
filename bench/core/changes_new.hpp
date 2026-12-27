// The transactions and deltas of changes.cpp as a program of the new library writes them.
#pragma once

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/transact.hpp>

#include <cstdint>
#include <string>

namespace changes {

using bench::Object;
using xbuffer::XWriter;

inline bool numbers(Object<model::Player>& object, std::uint32_t i, std::uint32_t heroes, bool keep) {
    return bool(transact(object.buffer(), [&](const model::Player& p, XWriter& w) {
        w.write(p.gold) -= i;
        w.write(p.heroes[i % heroes].level) += 1;
        w.entry(p.items, i % heroes) += 1;
        return keep;
    }));
}
inline bool rename(Object<model::Player>& object, std::uint32_t i, std::uint32_t heroes) {
    return bool(transact(object.buffer(), [&](const model::Player& p, XWriter& w) {
        w.write(p.gold) -= i;
        w.write(p.heroes[i % heroes].name) = i % 2 == 0 ? "hero by a name" : "hero with a name";
        return true;
    }));
}
inline bool append(Object<model::Player>& object, std::uint32_t i, std::uint32_t) {
    return bool(transact(object.buffer(), [&](const model::Player& p, XWriter& w) {
        if (p.log.size() >= 64) {
            w.write(p.log).clear();
        }
        w.append(p.log) = i;
        return true;
    }));
}

class Sender {
public:
    void next(Object<model::Bag>& object, std::string& frame, bool) {
        bench::need(bool(mSender.next(object.buffer(), frame)), "next");
    }
    void change(Object<model::Bag>& object, std::uint64_t at, bool swap, std::uint64_t other) {
        bench::need(bool(mSender.transact(object.buffer(), [&](const model::Bag& b, XWriter& w) {
            w.write(b.gold) -= 1;
            const auto& place = *(b.items.begin() + static_cast<std::ptrdiff_t>(at % b.items.size()));
            w.write(place.second.count) += 1;
            if (swap) {
                const std::uint64_t key = place.first;
                w.erase(b.items, key);
                model::Item& item = w.entry(b.items, other);
                item.name = "a sword of other length";
                item.affixes.push_back(3);
            }
            return true;
        })), "transact");
    }

private:
    xbuffer::XDeltaSender<model::Bag> mSender;
};

class Receiver {
public:
    bool apply(Object<model::Bag>& object, const std::string& frame) {
        return bool(mReceiver.apply(object.buffer(), frame, bench::LIMIT));
    }

private:
    xbuffer::XDeltaReceiver<model::Bag> mReceiver;
};

}  // namespace changes
