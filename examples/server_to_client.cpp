// A server keeps what each client sees in a buffer of its own and sends the bytes that changed since the last frame. Before
// that, both ends compare their versions of the messages.
#include "game.hpp"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/handshake.hpp>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace xbuffer;

namespace {

constexpr std::size_t VIEW_LIMIT = 256 << 10;

struct Server {
    XBuffer<game::View> view{VIEW_LIMIT};
    XDeltaSender<game::View> sender;

    // Only what the client can see is ever written here, so nothing else can leave the server.
    void tick() {
        const XStatus status = view.edit([](game::View& v) {
            v.tick += 1;
            const auto number = static_cast<std::uint32_t>(v.tick);
            for (auto&& [id, unit] : v.units) {
                unit.x += id % 2 == 0 ? 1 : -1;
            }
            v.units[number].name = "unit " + std::to_string(number);  // comes into view
            v.units.erase(number - 3);                                // leaves it
        });
        if (status.code() == XErrc::over_limit) {
            std::fprintf(stderr, "the view is too large for the client: %zu bytes\n", view.size_bytes());
        }
    }
    std::string next_frame() {
        std::string frame;
        const XDeltaFrame sent = sender.next(view, frame);
        return sent && !sent.empty() ? frame : std::string();
    }
};

struct Client {
    XBuffer<game::View> view;
    XDeltaReceiver<game::View> receiver;

    // False: the server has to send a whole frame.
    bool on_frame(std::string_view frame) {
        const XStatus status = receiver.apply(view, frame, VIEW_LIMIT * 4);
        if (!status) {
            std::printf("client: %s\n", status.message());
        }
        return bool(status);
    }
};

bool greet() {
    // Each end sends its hello first and looks at that of the other. A client of an old version gets the names of the messages
    // that it cannot exchange, and asks for an update.
    const std::string from_client = handshake_hello<game::View, game::MoveOrder>();
    std::vector<std::string_view> different;
    const XStatus status = handshake_check<game::View, game::MoveOrder, game::Player>(from_client, &different);
    for (const std::string_view name : different) {
        std::printf("server: the client has another version of %.*s\n", static_cast<int>(name.size()), name.data());
    }
    return bool(status);
}

}  // namespace

int main() {
    if (!greet()) {
        return 1;
    }
    Server server;
    Client client;
    for (int tick = 1; tick <= 6; ++tick) {
        server.tick();
        const std::string frame = server.next_frame();
        std::printf("tick %d: %zu bytes\n", tick, frame.size());
        if (tick == 4) {
            continue;  // this frame is lost
        }
        if (!client.on_frame(frame)) {
            server.sender.restart();  // the next frame is whole
            if (!client.on_frame(server.next_frame())) {
                return 1;
            }
        }
    }
    std::string sent, shown;
    return server.view.pack(sent) && client.view.pack(shown) && sent == shown ? 0 : 1;
}
