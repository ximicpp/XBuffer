// This file is in a program twice, and both include all of the library: test_two_files, and test_settings_differ, which must not link.
#include "game.hpp"

#include <xbuffer/ext/big_endian.hpp>
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/ext/handshake.hpp>
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/ext/untyped_content.hpp>
#include <xbuffer/image.hpp>

int FUNCTION() {
    lib::XBuffer<game::Unit<game::Lib>> buffer;
    return buffer.edit([](auto& unit) { unit.name = "name"; }) ? 0 : 1;
}
