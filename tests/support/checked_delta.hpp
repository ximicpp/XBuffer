#pragma once
// A delta, received as every link receives it, then the full check of the image it leaves: what a
// sender's deltas add up to must be a message that load() accepts.
#include "../../contrib/delta/xbuffer_delta.hpp"

namespace xbuffer_test {
template <class T>
xbuffer::XStatus verify_image(xbuffer::XUntypedBuffer& held) {
    using namespace xbuffer;
    XBufferCore& core = held;
    return detail::try_v([&] {
        return detail::verify_loaded_image(*detail::find_root<T>(core), core, nullptr, "the image after a delta");
    });
}
template <class T>
xbuffer::XStatus apply_checked(xbuffer::XUntypedBuffer& held, xbuffer::XByteView delta, xbuffer::XDeltaCursor& cursor) {
    using namespace xbuffer;
    XReceiver<XLink::from_server> rx(maximum_capacity(XUntypedBuffer::DEFAULT_MAXIMUM_CAPACITY));
    if (XStatus status = apply_delta<T>(rx, held, delta, cursor); !status) return status;
    return verify_image<T>(held);
}
template <class T>
xbuffer::XStatus apply_checked(xbuffer::XBuffer<T>& held, xbuffer::XByteView delta, xbuffer::XDeltaCursor& cursor) {
    return apply_checked<T>(held.raw(), delta, cursor);
}
}  // namespace xbuffer_test
