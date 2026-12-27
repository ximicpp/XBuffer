// Buffers that a program shares with its shared libraries: whichever of them made a buffer, gave it memory, moved it or fell
// short of memory, any other can go on with it and destroy it. Memory returns to the library it came from.
//
//   test_libraries [grow]   grow: containers grow in another library than the one that opened the edit(). This ends the
//                           program, or works with XBUFFER_SHARED_SCOPES.
#include "library_side.hpp"
#include "verify.hpp"

#include <csignal>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

extern "C" {
side::Functions side_a();
side::Functions side_b();
}

namespace {

using side::Buffer;
using side::Message;
using Model = game::Unit<game::Std>;

void each_with_each(const std::vector<side::Functions>& sides) {
    int number = 0;
    for (const auto& maker : sides) {
        for (const auto& changer : sides) {
            for (const auto& mover : sides) {
                for (const auto& destroyer : sides) {
                    test::gWhere = "combination " + std::to_string(number++);
                    Buffer* const first = maker.create();
                    Buffer* const second = destroyer.create();
                    Model model{};
                    // More each time, so that every library has its turn to give memory.
                    std::uint32_t items = 5;
                    for (const auto* one : {&maker, &changer, &mover, &destroyer, &maker}) {
                        EXPECT(one->change(*first, items));
                        side::fill(model, items);
                        items *= 2;
                    }
                    test::verify(*first, model);
                    mover.move(*first, *second);
                    test::verify(*second, model);
                    EXPECT(changer.load(*first, test::packed(*second)));
                    EXPECT(mover.change(*first, 300));
                    side::fill(model, 300);
                    test::verify(*first, model);
                    destroyer.destroy(first);
                    changer.destroy(second);
                }
            }
        }
    }
    test::gWhere.clear();
}

#if TEST_HEAP
// A library without memory takes its reserve. Whoever joins or destroys the buffer gives it back.
void reserves(const std::vector<side::Functions>& sides) {
    for (std::size_t i = 0; i != 3 * sides.size() * sides.size(); ++i) {
        test::gWhere = "reserve, step " + std::to_string(i);
        const auto& changer = sides[i % sides.size()];
        const auto& other = sides[i / sides.size() % sides.size()];
        Buffer* const buffer = other.create();
        Model model{};
        EXPECT(changer.change(*buffer, 3));
        side::fill(model, 3);
        changer.set_heap(true);
        EXPECT(changer.change(*buffer, 200));
        side::fill(model, 200);
        EXPECT(test::content_in(*buffer) == test::content_of(model));
        changer.set_heap(false);
        if (i % 2 == 0) {
            EXPECT(other.borrow(*buffer));
            test::verify(*buffer, model);
        }
        other.destroy(buffer);
    }
    test::gWhere.clear();
}
#endif

int grow_in_another_library() {
    std::signal(SIGABRT, [](int) { std::_Exit(1); });  // CTest looks at the message, but not after a signal
    Buffer buffer;
    Model model{};
    const lib::XStatus status = buffer.edit([](Message& unit) {
        side_a().grow(unit, 100);
        side_b().grow(unit, 200);
    });
    side::fill(model, 100);
    side::fill(model, 200);
    EXPECT(status);
    test::verify(buffer, model);
    return test::finish("test_libraries grow");
}

}  // namespace

int main(int argc, char**) {
    if (argc > 1) {
        return grow_in_another_library();
    }
    const std::vector<side::Functions> sides{side::functions(), side_a(), side_b()};
    each_with_each(sides);
#if TEST_HEAP
    reserves(sides);
#endif
    return test::finish("test_libraries");
}
