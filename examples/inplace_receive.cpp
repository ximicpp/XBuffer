// Receive in place: a message goes from the socket straight into the buffer
// that will hold it (docs/USER_GUIDE.md section 4.5, docs/GETTING_STARTED.md).
//
// The usual receive collects a whole message in a packet buffer and then
// reload() copies it into the held buffer. XReceiver::prepare() gives the held
// buffer's own bytes to receive into, and commit() runs the same checks as
// reload() on them where they lie: one copy and the packet buffer less.
//
// Best practices shown here:
//   - The length comes from your own framing and is checked before prepare().
//   - One held buffer per peer; a refused message leaves it empty and the next
//     message is received into the same storage.
//   - Nothing reads the buffer between prepare() and commit(): it has no
//     content then. A connection that closes halfway needs no clean-up.
#include "game_protocol.hpp"
#include "../xbuffer_receiver.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace {

constexpr std::size_t kPlayerLimit = 256 << 10;

MaximumCapacity player_cap() {
    return maximum_capacity(kPlayerLimit).with_growth(XGrowPolicy::Automatic);
}

// A stream socket: the bytes arrive in pieces, whatever the message sizes.
class Stream {
public:
    void send(std::string_view bytes) { bytes_.append(bytes); }
    // As recv(): at most `room` bytes, 0 when the peer has closed.
    std::size_t recv(std::byte* to, std::size_t room) {
        const std::size_t n = std::min({room, bytes_.size() - at_, std::size_t{700}});
        if (n != 0) std::memcpy(to, bytes_.data() + at_, n);
        at_ += n;
        return n;
    }

private:
    std::string bytes_;
    std::size_t at_ = 0;
};

// The framing: a 4-byte length, then the wire.
void send_player(Stream& to, XBuffer<PlayerState>& player) {
    std::string wire;
    player.save_verified_into(wire);
    const auto size = static_cast<std::uint32_t>(wire.size());
    char length[sizeof(size)];
    std::memcpy(length, &size, sizeof(size));
    to.send({length, sizeof(length)});
    to.send(wire);
}

bool recv_all(Stream& from, std::byte* to, std::size_t size) {
    while (size != 0) {
        const std::size_t n = from.recv(to, size);
        if (n == 0) return false;
        to += n;
        size -= n;
    }
    return true;
}

enum class Got { message, refused, closed };

Got recv_player(Stream& from, XReceiver<XLink::server_peer>& rx, XBuffer<PlayerState>& player) {
    std::uint32_t size = 0;
    if (!recv_all(from, reinterpret_cast<std::byte*>(&size), sizeof(size))) return Got::closed;
    if (size > kPlayerLimit) return Got::closed;  // not our peer's framing: drop the connection

    auto room = rx.prepare(player, size);
    if (!room) return Got::closed;  // no memory for it
    if (!recv_all(from, room->data(), size)) return Got::closed;
    if (XStatus s = rx.commit(player, size); !s) {
        std::printf("refused a message of %u bytes (%s)\n", static_cast<unsigned>(size), to_string(s.code()));
        return Got::refused;
    }
    return Got::message;
}

}  // namespace

int main() {
    // The peer sends two states of one player, a broken message between them,
    // and closes in the middle of a fourth.
    Stream stream;
    {
        auto player = XBuffer<PlayerState>::create(4096, player_cap());
        auto p = player.root();
        p.player_id() = 1001;
        p.level() = 12;
        p.gold() = 500;
        p.name() = "Alice";
        for (std::uint32_t item = 0; item < 600; ++item) p.items().push_back(item);
        send_player(stream, player);

        const std::uint32_t broken_size = 100;
        char length[sizeof(broken_size)];
        std::memcpy(length, &broken_size, sizeof(broken_size));
        stream.send({length, sizeof(length)});
        stream.send(std::string(broken_size, 'x'));

        p.level() = 13;
        send_player(stream, player);
        stream.send({length, sizeof(length)});
        stream.send("half");
    }

    XReceiver<XLink::server_peer> rx{player_cap()};
    XBuffer<PlayerState> player;  // no storage until the first message
    int messages = 0;
    int refused = 0;
    for (Got got; (got = recv_player(stream, rx, player)) != Got::closed;) {
        if (got == Got::refused) {
            ++refused;
            continue;
        }
        ++messages;
        player.root().gold() += 250;  // changed where it was received
        std::printf("player %llu: level %d, gold %lld, %zu items\n",
                    static_cast<unsigned long long>(player.root().player_id()), int(player.root().level()),
                    static_cast<long long>(player.root().gold()), std::size_t(player.root().items().size()));
    }

    // The connection closed halfway through a message: the buffer has no
    // content, and is ready for the next connection.
    const bool same = messages == 2 && refused == 1 && !player.has_root();
    std::printf("%s\n", same ? "OK" : "MISMATCH");
    return same ? 0 : 1;
}
