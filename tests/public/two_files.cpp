// This file is in a program twice, and both include the whole library: test_two_files, and test_settings_differ, which must
// not link.
#include "game.hpp"

#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/share.hpp>

int FUNCTION() {
    lib::XBuffer<game::Unit<game::Lib>> buffer;
    buffer[buffer->name] = "name";
    return buffer.borrow() ? 0 : 1;
}
