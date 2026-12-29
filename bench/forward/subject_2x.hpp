// XBuffer 2.x, from the root of a checkout of afee66e2.
#pragma once

#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include "slg/generic.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <utility>

namespace forward {

using Bytes = std::span<const std::byte>;
inline constexpr std::size_t LIMIT = std::size_t{1} << 26;
inline xbuffer::XReceiver<xbuffer::XLink::server_peer> peer(xbuffer::maximum_capacity(LIMIT));

template <class T>
class Object {
public:
    using Incoming = std::size_t;

    bool load(Bytes message) { return bool(peer.reload(mBuffer, message)); }
    std::byte* prepare(Incoming& incoming, std::size_t bytes) {
        incoming = bytes;
        const auto room = peer.prepare(mBuffer, bytes);
        return room ? room->data() : nullptr;
    }
    bool commit(Incoming& incoming) { return bool(peer.commit(mBuffer, incoming)); }
    template <class F>
    bool change(F&& f) {
        return bool(mBuffer.edit([&](T& root) { f(slg::direct, root); }));
    }
    Bytes image() { return mBuffer.borrow_wire(mScratch); }

private:
    xbuffer::XBuffer<T> mBuffer = xbuffer::XBuffer<T>::create(1024, xbuffer::maximum_capacity(LIMIT));
    static inline std::string mScratch;   // for a message that cannot be borrowed as it is
};

template <class T, class F>
bool look(Bytes message, F&& f) {
    const auto view = peer.view<T>(message);
    if (view) {
        f(slg::direct, **view);
    }
    return bool(view);
}

}  // namespace forward
