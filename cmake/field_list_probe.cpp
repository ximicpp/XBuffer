// Configure-time probe of the C++20/C++23 builds: the full library compiles and
// links with records described by XBUFFER_RECORD, without reflection.
#include "xbuffer.hpp"

#ifdef __cpp_impl_reflection
#error "the C++20/C++23 build must not use P2996 reflection"
#endif

struct FieldListProbe {
    int value = 7;
};
XBUFFER_RECORD(FieldListProbe, value)

int main() {
    auto buffer = xbuffer::XUntypedBuffer::create<FieldListProbe>();
    return buffer.root<FieldListProbe>().value == 7 ? 0 : 1;
}
