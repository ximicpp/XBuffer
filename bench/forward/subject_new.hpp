// What the program measures: include/xbuffer. subject_core.hpp and subject_2x.hpp give the other versions the same functions.
#pragma once

#include <xbuffer/xbuffer.hpp>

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
    // The memory of the object, for a message of this size that is still arriving.
    std::byte* prepare(Incoming& incoming, std::size_t bytes) {
        incoming.emplace(PEER.prepare(mBuffer, bytes));
        return *incoming ? incoming->data() : nullptr;
    }
    bool commit(Incoming& incoming) { return bool(incoming->commit(mBuffer)); }
    template <class F>
    bool change(F&& f) {
        f(mBuffer, *mBuffer);
        return true;
    }
    Bytes image() {
        const xbuffer::XWire wire = mBuffer.borrow();
        return wire ? Bytes(wire.data(), wire.size()) : Bytes();
    }

private:
    xbuffer::XBuffer<T> mBuffer{LIMIT};
};

// f(in, root) reads a message where it lies.
template <class T, class F>
bool look(Bytes message, F&& f) {
    const auto view = PEER.view<T>(message);
    if (view) {
        f(view, *view);
    }
    return bool(view);
}

}  // namespace forward
