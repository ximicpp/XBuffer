// Writes World.g.cs, the C# code of the messages in examples/game_protocol.hpp.
//   generate World.g.cs
#include "../../../examples/game_protocol.hpp"
#include "../../../xbuffer_csharp.hpp"

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    return xbuffer::csharp::generate<WorldView, MoveOrder>(argv[1], {.name_space = "Game"});
}
