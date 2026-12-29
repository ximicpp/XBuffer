// The transactions and deltas of changes.cpp as a program of 2.x writes them.
#pragma once

#include "contrib/delta/xbuffer_delta.hpp"

#include <cstdint>
#include <string>

namespace changes {

using bench::Object;

inline bool numbers(Object<model::Player>& object, std::uint32_t i, std::uint32_t heroes, bool keep) {
    return bool(object.buffer().transact([&](auto p) {
        p.gold() -= i;
        p.heroes()[i % heroes].level() += 1;
        p.items()[i % heroes] += 1;
        return keep;
    }));
}
inline bool rename(Object<model::Player>& object, std::uint32_t i, std::uint32_t heroes) {
    return bool(object.buffer().transact([&](auto p) {
        p.gold() -= i;
        p.heroes()[i % heroes].name() = i % 2 == 0 ? "hero by a name" : "hero with a name";
        return true;
    }));
}
inline bool append(Object<model::Player>& object, std::uint32_t i, std::uint32_t) {
    return bool(object.buffer().transact([&](auto p) {
        if (p.log().size() >= 64) {
            p.log().clear();
        }
        p.log().push_back(i);
        return true;
    }));
}
inline bool exchange(Object<model::Player>& object, std::uint32_t i, std::uint32_t heroes) {   // an entry of a map goes and comes
    return bool(object.buffer().transact([&](auto p) {
        p.items().erase(i % heroes);
        p.items()[i % heroes] = i;
        return true;
    }));
}

class Sender {
public:
    void next(Object<model::Bag>& object, std::string& frame, bool declared) {
        xbuffer::save_delta_into(object.buffer(), frame, mBase, xbuffer::XDeltaOptions{.touched_only = declared});
    }
    void change(Object<model::Bag>& object, std::uint64_t at, bool swap, std::uint64_t other) {
        bench::need(bool(object.buffer().transact([&](auto b) {
            b.gold() -= 1;
            const auto& items = object.buffer().plain_root().items;
            const std::uint64_t key = (items.begin() + static_cast<std::ptrdiff_t>(at % items.size()))->first;
            b.items()[key].count() += 1;
            if (swap) {
                b.items().erase(key);
                auto item = b.items()[other];
                item.name() = "a sword of other length";
                item.affixes().push_back(3);
            }
            return true;
        })), "transact");
    }

private:
    xbuffer::XDeltaBaseline mBase;
};

class Receiver {
public:
    bool apply(Object<model::Bag>& object, const std::string& frame) {
        static const xbuffer::XReceiver<xbuffer::XLink::from_server> receiver(xbuffer::maximum_capacity(bench::LIMIT));
        return bool(apply_delta(receiver, object.buffer(), frame, mCursor));
    }

private:
    xbuffer::XDeltaCursor mCursor;
};

}  // namespace changes
