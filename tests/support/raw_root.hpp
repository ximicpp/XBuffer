#ifndef XBUFFER_TEST_RAW_ROOT_HPP
#define XBUFFER_TEST_RAW_ROOT_HPP

// Unverified buffers for the tests. A buffer built from bytes with the
// XUntypedBuffer constructors has no typed root access (root<T>() refuses);
// the library has no entry that reads its root since load_unverified and
// unsafe_root were removed after 2.0.0. The tests that check what such a
// buffer refuses, the storage under a payload, or that root<T>() serves
// exactly the root the payload holds, read it here. Include it by its bare
// name with tests/support on the include path.

#include "xbuffer.hpp"

#include <cstddef>
#include <optional>
#include <span>

namespace xbuffer_test {

// The bytes as they are, without verification: what load_unverified did.
inline xbuffer::XUntypedBuffer load_raw(xbuffer::XByteView bytes,
                                        std::optional<xbuffer::MaximumCapacity> cap = std::nullopt) {
    const std::span<const std::byte> data = bytes;
    const auto* chars = reinterpret_cast<const char*>(data.data());
    return cap ? xbuffer::XUntypedBuffer(chars, data.size_bytes(), *cap)
               : xbuffer::XUntypedBuffer(chars, data.size_bytes());
}

// The root object at the payload's root offset, whatever the buffer's typed
// access says.
template <class T>
bool raw_has_root(xbuffer::XUntypedBuffer& buffer) {
    return xbuffer::detail::find_root<T>(buffer) != nullptr;
}

template <class T>
T& raw_root(xbuffer::XUntypedBuffer& buffer) {
    T* root = xbuffer::detail::find_root<T>(buffer);
    if (!root) {
        XBUFFER_THROW(xbuffer::XException(xbuffer::XErrc::no_root, "raw_root<T>(): no root object in buffer"));
    }
    return *root;
}

} // namespace xbuffer_test

#endif
