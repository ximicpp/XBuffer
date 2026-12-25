// The calls of contrib/delta, also over a library up to 2.5, where they are member functions: the base of a comparison
// may be one.
#pragma once
#include "xbuffer_receiver.hpp"
#if __has_include("contrib/delta/xbuffer_delta.hpp")
#  include "contrib/delta/xbuffer_delta.hpp"
#else
namespace xbuffer {
template <class T>
XBUFFER_DETAIL_INLINE XDeltaStats save_delta_into(XUntypedBuffer& b, std::string& out, XDeltaBaseline& base,
                                                  XDeltaOptions options = {}) {
    return b.template save_delta_into<T>(out, base, options);
}
template <class T>
XBUFFER_DETAIL_INLINE XDeltaStats save_delta_into(XBuffer<T>& b, std::string& out, XDeltaBaseline& base,
                                                  XDeltaOptions options = {}) {
    return b.save_delta_into(out, base, options);
}
template <class T, XLink L>
XBUFFER_DETAIL_INLINE XStatus apply_delta(XReceiver<L>& rx, XUntypedBuffer& b, XByteView delta, XDeltaCursor& cursor) {
    return rx.template apply_delta<T>(b, delta, cursor);
}
} // namespace xbuffer
#endif
