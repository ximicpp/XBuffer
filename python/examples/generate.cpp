// Writes messages.py, the Python module of the messages that the C# example has too.
//   generate messages.py
#include "../../csharp/examples/world/protocol.hpp"

#include <xbuffer/ext/python.hpp>

int main(int argc, char** argv) {
    return argc == 2 ? xbuffer::python::generate<WorldView, MoveOrder>(argv[1]) : 2;
}
