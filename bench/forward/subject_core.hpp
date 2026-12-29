// The version of rewrite/core, from include/xbuffer of a checkout of it.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include "slg/generic.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <utility>

namespace forward {

using Bytes = std::span<const std::byte>;
inline constexpr std::size_t LIMIT = std::size_t{1} << 26;
inline constexpr xbuffer::XReceiver<xbuffer::XLink::trusted> PEER(LIMIT);

template <class T>
class Object {
public:
    using Incoming = std::optional<xbuffer::XIncoming<T>>;

    bool load(Bytes message) { return bool(PEER.load(mBuffer, message)); }
    std::byte* prepare(Incoming& incoming, std::size_t bytes) {
        incoming.emplace(PEER.prepare(mBuffer, bytes));
        return *incoming ? incoming->data() : nullptr;
    }
    bool commit(Incoming& incoming) { return bool(incoming->commit(mBuffer)); }
    template <class F>
    bool change(F&& f) {
        return bool(mBuffer.edit([&](T& root) { f(slg::direct, root); }));
    }
    Bytes image() {
        const xbuffer::XWire wire = mBuffer.borrow();
        return wire ? Bytes(wire.data(), wire.size()) : Bytes();
    }

private:
    xbuffer::XBuffer<T> mBuffer{LIMIT};
};

template <class T, class F>
bool look(Bytes message, F&& f) {
    const auto view = PEER.view<T>(message);
    if (view) {
        f(slg::direct, *view);
    }
    return bool(view);
}

}  // namespace forward
