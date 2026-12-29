// The C++ part of a game: it holds the world, moves the units, and sends the world to the clients. The rules of the game are in
// C# (Program.cs), which reads and changes the same memory.
#include "../world/protocol.hpp"

#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/share.hpp>

#include <cstdint>
#include <string>

#if defined(_WIN32)
#  define GAME_API extern "C" __declspec(dllexport)
#else
#  define GAME_API extern "C" __attribute__((visibility("default")))
#endif

struct Game {
    xbuffer::XShared<WorldView> world;          // in place of XBuffer<WorldView>
    xbuffer::XDeltaSender<WorldView> sender;
    std::string frame;
};

GAME_API Game* game_new() { return new Game; }
GAME_API void game_free(Game* game) { delete game; }
GAME_API void* game_world(Game* game) { return game->world.handle(); }

// Works between two changes of C#, and also when an Edit of C# calls it: then it is a part of that Edit.
GAME_API void game_move(Game* game, std::int32_t dx, std::int32_t dy) {
    static_cast<void>(game->world.edit([&](WorldView& world) {
        ++world.tick;
        for (Unit& unit : world.units) {
            unit.x += dx;
            unit.y += dy;
        }
    }));
}

// What has changed since the last call, whoever changed it. Everything that takes an XBuffer<T> works in use().
GAME_API const void* game_frame(Game* game, std::int32_t* bytes) {
    const auto frame = game->world.use([&](xbuffer::XBuffer<WorldView>& buffer) { return game->sender.next(buffer, game->frame); });
    *bytes = static_cast<std::int32_t>(frame ? frame.size() : 0);
    return game->frame.data();
}
