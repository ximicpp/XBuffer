// Borrowed send: sending the buffer's own memory without copying it first
// (docs/USER_GUIDE.md section 4.6).
//
// save_verified() gives a copy the caller owns. borrow_wire() gives the same
// bytes where they already are, in the buffer, for a program that sends them
// at once. The rule: while an XBorrowedWire exists, the buffer it came from
// (and the string given to borrow_wire) must not change. Tests and debug
// builds with XBUFFER_USE_CHECK=1 stop at the operation that breaks it.
#include "../xbuffer.hpp"
#include "../xbuffer_receiver.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

using namespace xbuffer;

struct Unit {
    std::uint64_t id{};
    std::int32_t x{};
    std::int32_t y{};
    XString name;
    XVector<std::int32_t> buffs;
};
XBUFFER_RECORD(Unit, id, x, y, name, buffs)
XBUFFER_REGISTER_SCHEMA_NAME(Unit, "example.borrowed_send.Unit")

namespace {

// Stands for a socket: a blocking send, which has read the bytes when it
// returns. (A send the system finishes later, such as io_uring or a zero-copy
// send, needs the XBorrowedWire until its completion arrives.)
struct Connection {
    std::vector<std::string> frames;
    std::size_t bytes = 0;

    void send(std::string_view frame) {
        frames.emplace_back(frame);
        bytes += frame.size();
    }
    // One call for many pieces, as writev takes them.
    void send_all(const std::vector<XBorrowedWire>& pieces) {
        for (const XBorrowedWire& piece : pieces) send(piece);
    }
};

XBuffer<Unit> make_unit(std::uint64_t id) {
    auto unit = XBuffer<Unit>::create();
    (void)unit.edit([&](Unit& u) {
        u.id = id;
        u.name = "a unit on the move";
        for (std::int32_t i = 0; i < 8; ++i) u.buffs.push_back(i);
    });
    return unit;
}

}  // namespace

int main() {
    Connection link;
    std::vector<XBuffer<Unit>> units;
    for (std::uint64_t id = 1; id <= 20; ++id) units.push_back(make_unit(id));

    // 1. One object. With a string to fall back on there is always a wire: the
    //    buffer's own bytes, or, when a save would write something else (a
    //    compact wire after many edits), a save into `scratch`.
    std::string scratch;   // reused for every send
    for (int tick = 0; tick < 3; ++tick) {
        {
            const XBorrowedWire wire = units[0].borrow_wire(scratch);
            link.send(wire);
        }   // the borrow ends here; now the unit may change
        (void)units[0].edit([](Unit& u) { u.x += 1; });
    }

    // 2. Many objects in one send. Each XBorrowedWire stays in `rows` until the
    //    send is over; a unit that cannot be borrowed is saved into a string of
    //    its own (a deque, so the earlier strings do not move).
    (void)units[3].edit([](Unit& u) {   // grew and shrank: a save sends this one compact
        u.buffs.resize(4000);
        u.buffs.resize(8);
    }, 32 << 10);
    {
        std::vector<XBorrowedWire> rows;
        std::deque<std::string> saved;
        for (XBuffer<Unit>& unit : units) {
            if (auto wire = unit.borrow_wire()) rows.push_back(*wire);
            else rows.push_back(unit.borrow_wire(saved.emplace_back()));
        }
        link.send_all(rows);
        std::printf("sent %zu units in one call, %zu of them saved first\n", rows.size(), saved.size());
    }

    // The receiver cannot tell how a wire was sent.
    XReceiver<XLink::from_server> rx(maximum_capacity(1 << 20));
    XBuffer<Unit> held;
    std::uint64_t ids = 0;
    for (const std::string& frame : link.frames) {
        if (XStatus s = rx.reload(held, frame); !s) {
            std::printf("refused: %s\n", to_string(s.code()));
            return 1;
        }
        ids += held.root().id();
    }
    std::printf("received %zu frames, %zu bytes\n", link.frames.size(), link.bytes);
    return ids == 3 + 210 ? 0 : 1;
}
