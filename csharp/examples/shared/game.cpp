// The C++ part of a game: it holds the world, moves the units, and packs the world for the clients. The rules of the game are in
// C# (Program.cs), which reads and changes the same memory.
#include "../world/protocol.hpp"

#include <xbuffer/ext/share.hpp>

#include <cstdint>
#include <string>

#if defined(_WIN32)
#  define GAME_API extern "C" __declspec(dllexport)
#else
#  define GAME_API extern "C" __attribute__((visibility("default")))
#endif

struct Game {
    xbuffer::XShared<WorldView> world;   // in place of XBuffer<WorldView>
    std::string frame;
};

GAME_API Game* game_new() { return new Game; }
GAME_API void game_free(Game* game) { delete game; }
GAME_API void* game_world(Game* game) { return game->world.address(); }

// C# can call this in the middle of its own changes.
GAME_API void game_move(Game* game, std::int32_t dx, std::int32_t dy) {
    xbuffer::XBuffer<WorldView>& world = *game->world;
    ++world->tick;
    for (Unit& unit : world[world->units]) {
        unit.x += dx;
        unit.y += dy;
    }
}

GAME_API const void* game_frame(Game* game, std::int32_t* bytes) {
    xbuffer::XBuffer<WorldView>& world = *game->world;
    static_cast<void>(world.tidy());   // once in each round of the game
    *bytes = world.pack(game->frame) ? static_cast<std::int32_t>(game->frame.size()) : 0;
    return game->frame.data();
}
