// Must not compile: a client uplink receiver never admits unchecked data, a
// receive in place included.
#include "../../xbuffer_receiver.hpp"
using namespace xbuffer;

struct ClientRoot { std::uint32_t x{}; };
XBUFFER_RECORD_DERIVED(ClientRoot, (), x)

int main() {
    XReceiver<XLink::from_client> rx(maximum_capacity(4096));
    auto dst = XBuffer<ClientRoot>::create(4096, maximum_capacity(4096));
    auto room = rx.prepare(dst, 100);
    return room && rx.commit<XCheck::admit>(dst, 100) ? 0 : 1;
}
