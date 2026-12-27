// The handshake: when a connection opens, both ends exchange the names and fingerprints of their messages and learn which
// ones they cannot exchange. Without it the first such message is refused with wrong_type.
// docs/rewrite/API.md, "Handshake".
#pragma once

#include <xbuffer/status.hpp>
#include <xbuffer/type.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xbuffer {

namespace image {

struct Greeting {
    std::string_view name;
    std::uint64_t type;
};

std::string write_hello(std::span<const Greeting> messages);
XStatus read_hello(std::span<const Greeting> messages, XBytes hello, std::vector<std::string_view>* different);

}  // namespace image

// What to send first. Ts are the messages this program exchanges on the connection.
template <class... Ts>
std::string handshake_hello() {
    const image::Greeting messages[] = {{image::MessageName<Ts>::value, fingerprint<Ts>()}...};
    return image::write_hello(messages);
}

// Compares the hello of the other end. ok: every message that both know has the same fields. wrong_type: some have not, and
// `different` receives their names, those of this program's XBUFFER_MESSAGE lines, which are always valid. damaged: not a
// hello. The bytes may come from anywhere.
template <class... Ts>
XStatus handshake_check(XBytes hello, std::vector<std::string_view>* different = nullptr) {
    const image::Greeting messages[] = {{image::MessageName<Ts>::value, fingerprint<Ts>()}...};
    return image::read_hello(messages, hello, different);
}

}  // namespace xbuffer
