// Messages as they travel. A host with the highest byte first has its own order in its memory, and so in what pack() and
// borrow() give and what a receiver takes. There a test that compares bytes, or takes those of checker.hpp, converts them, as
// a program does that sends and receives. On all other hosts nothing happens.
#pragma once

#include "library.hpp"
#include "support.hpp"

#ifdef XBUFFER_BIG_ENDIAN
#include <xbuffer/ext/big_endian.hpp>
#endif

#include <cstddef>
#include <string>
#include <utility>

namespace test {

template <class T>
std::string to_wire(std::string message) {
#ifdef XBUFFER_BIG_ENDIAN
    EXPECT(lib::to_little_endian<T>(message));
#endif
    return message;
}

// The first step of receiving. Not ok: the message is refused here already.
template <class T, class Receiver>
lib::XStatus from_wire([[maybe_unused]] const Receiver& receiver, [[maybe_unused]] std::string& message) {
#ifdef XBUFFER_BIG_ENDIAN
    return lib::to_host_order<T>(receiver, message);
#else
    return lib::XErrc::ok;
#endif
}
// The same for a message without a fault.
template <class T>
std::string from_wire(std::string message) {
    EXPECT(from_wire<T>(lib::XReceiver<lib::XLink::trusted>(message.size()), message));
    return message;
}

}  // namespace test
