// Writes World.g.cs, the C# code of the messages in protocol.hpp.
//   generate World.g.cs
#include "protocol.hpp"

#include <xbuffer/ext/csharp.hpp>

int main(int argc, char** argv) {
    return argc == 2 ? xbuffer::csharp::generate<WorldView, MoveOrder>(argv[1], {.name_space = "Game"}) : 2;
}
