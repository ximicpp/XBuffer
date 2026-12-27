// Two files of one program include all of the library: test_two_files consists of this file twice.
#include "game.hpp"

#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/image.hpp>

int FUNCTION() {
    lib::XBuffer<game::Unit<game::Lib>> buffer;
    return buffer.edit([](auto& unit) { unit.name = "name"; }) ? 0 : 1;
}
