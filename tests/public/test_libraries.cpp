// Buffers that a program shares with its shared libraries: whichever of them made a buffer, changed it, moved it or fell short
// of memory, any other can go on with it and destroy it. Its memory comes from the library that made it, and returns there.
#include "library_side.hpp"
#include "verify.hpp"

#include <string>
#include <utility>
#include <vector>

extern "C" {
side::Functions side_a();
side::Functions side_b();
}

namespace {

using game::Direct;
using side::Buffer;
using side::Message;
using Model = game::Unit<game::Std>;
using Sides = std::vector<side::Functions>;

void each_with_each(const Sides& sides) {
    int number = 0;
    for (const auto& maker : sides) {
        for (const auto& changer : sides) {
            for (const auto& mover : sides) {
                for (const auto& destroyer : sides) {
                    test::gWhere = "combination " + std::to_string(number++);
                    Buffer* const first = maker.create();
                    Buffer* const second = destroyer.create();
                    Model model{};
                    // More each time, so that each of them needs memory.
                    std::uint32_t items = 5;
                    for (const auto* one : {&maker, &changer, &mover, &destroyer, &maker}) {
                        one->change(*first, items);
                        side::fill(Direct{}, model, items);
                        items *= 2;
                    }
                    test::verify(*first, model);
                    mover.move(*first, *second);
                    test::verify(*second, model);
                    EXPECT(changer.load(*first, test::packed(*second)));
                    mover.change(*first, 300);
                    side::fill(Direct{}, model, 300);
                    test::verify(*first, model);
                    EXPECT(changer.receive(*second, *second, test::packed(*first)));
                    EXPECT(mover.receive(*first, *second, test::packed(*second)));
                    test::verify(*second, model);
                    test::verify(*first, test::EMPTY<Model>);
                    destroyer.destroy(first);
                    changer.destroy(second);
                }
            }
        }
    }
    test::gWhere.clear();
}

// One function of a library calls another one, with a root that it has already.
void in_turns(const Sides& sides) {
    Buffer buffer;
    Model model{};
    // Small ones in the first piece of memory, large ones in several.
    for (const std::uint32_t items : {2u, 100u, 5000u, 10u}) {
        Message& root = *buffer;
        for (const auto& one : sides) {
            one.grow(buffer, root, items);
            side::fill(Direct{}, model, items);
        }
        test::verify(buffer, model);
    }
}

constexpr bool COUNTS_ALL_LIBRARIES = false;   // until a message notices that another library than its maker's drops something

// Nobody tells the message of a record that is dropped, wherever that is, but it does not grow without end, and one for players
// never contains what was dropped.
void dropped(const Sides& sides) {
    for (std::size_t maker = 0; maker != sides.size(); ++maker) {
        for (std::size_t dropper = 0; dropper != sides.size(); ++dropper) {
            if (dropper != maker && !COUNTS_ALL_LIBRARIES) {
                continue;
            }
            test::gWhere = "library " + std::to_string(dropper) + " drops what library " + std::to_string(maker) + " has made";
            Buffer* const buffer = sides[maker].create();
            Model model{};
            sides[maker].change(*buffer, 20);
            side::fill(Direct{}, model, 20);
            const std::size_t size = test::borrowed(*buffer).size();
            for (int i = 0; i != 2000; ++i) {
                sides[dropper].drop(*buffer, 7);
                (*buffer)[(*buffer)[(*buffer)->items][7].name] = "a new item, whose name is " + std::to_string(i % 9);
                EXPECT(sides[maker].borrow(*buffer));
            }
            model.items[7] = {};
            model.items[7].name = "a new item, whose name is " + std::to_string(1999 % 9);
            EXPECT_THAT(buffer->size_bytes() < 2 * size + 2048,
                        std::to_string(buffer->size_bytes()) + " bytes, before " + std::to_string(size));
            test::verify(*buffer, model);
            sides[maker].destroy(buffer);
        }
        if (maker != 0 && !COUNTS_ALL_LIBRARIES) {
            continue;
        }
        test::gWhere = "library " + std::to_string(maker) + " drops something of a message for players";
        lib::XBuffer<side::Marked> marked;
        marked[marked[marked->items].emplace_back().name] = "a secret, which must go with its record";
        EXPECT(marked.borrow());
        sides[maker].drop_marked(marked, 0);
        EXPECT(test::borrowed(marked).find("secret") == std::string::npos);
        test::verify_itself(marked);
    }
    test::gWhere.clear();
}

#if TEST_HEAP
// A library without memory takes its reserve. Whoever joins the pieces or destroys the buffer gives it back.
void reserves(const Sides& sides) {
    for (std::size_t i = 0; i != 3 * sides.size() * sides.size(); ++i) {
        test::gWhere = "reserve, step " + std::to_string(i);
        const auto& maker = sides[i % sides.size()];
        const auto& other = sides[i / sides.size() % sides.size()];
        Buffer* const buffer = maker.create();
        Model model{};
        other.change(*buffer, 3);
        side::fill(Direct{}, model, 3);
        maker.set_heap(true);
        other.change(*buffer, 12);
        side::fill(Direct{}, model, 12);
        EXPECT(test::content_in(*buffer) == test::content_of(model));
        maker.set_heap(false);
        if (i % 2 == 0) {
            EXPECT(other.borrow(*buffer));
            test::verify(*buffer, model);
        }
        other.destroy(buffer);
    }
    test::gWhere.clear();
}
#endif

}  // namespace

int main() {
    const Sides sides{side::functions(), side_a(), side_b()};
    each_with_each(sides);
    in_turns(sides);
    dropped(sides);
#if TEST_HEAP
    reserves(sides);
#endif
    return test::finish("test_libraries");
}
