// Buffers that a program shares with its shared libraries: whichever of them made a buffer, gave it memory, moved it or fell
// short of memory, any other can go on with it and destroy it. Memory returns to the library it came from.
//
//   test_libraries               all of that
//   test_libraries grow          containers grow in another library than the one that opened the edit(). This ends the program,
//                                or works with XBUFFER_SHARED_SCOPES
//   test_libraries unload FILE   a library is unloaded after it lent memory to a buffer that goes on (Linux)
//
// test_libraries_deltas is the same program with transactions and deltas.
#include "library_side.hpp"
#include "verify.hpp"

#include <csignal>
#include <cstdlib>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef __linux__
#include <dlfcn.h>
#endif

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

#if TEST_WITH_DELTA
// Each step of a delta in another library: the change, the frame, and what the receiver does with it.
void deltas(const std::vector<side::Functions>& sides) {
    test::Random random(1);
    const auto any = [&]() -> const side::Functions& { return sides[random() % sides.size()]; };
    side::Sender* sender = any().create_sender();
    Buffer* const buffer = any().create();
    Buffer* const copy = any().create();
    side::Receiver receiver;
    Model model{};
    std::string frame;
    for (int i = 0; i != 300; ++i) {
        test::gWhere = "delta " + std::to_string(i);
        const std::uint32_t items = static_cast<std::uint32_t>(random() % (random() % 16 == 0 ? 600 : 20));
        const bool keep = random() % 4 != 0;
        EXPECT(any().transact(*sender, *buffer, items, keep) == (keep ? lib::XErrc::ok : lib::XErrc::refused));
        if (keep) {
            side::fill(model, items);
        }
        EXPECT(any().next(*sender, *buffer, frame));
        EXPECT(any().apply(receiver, *copy, frame));
        test::verify(*copy, model);
        if (random() % 32 == 0) {
            side::Sender* const other = any().create_sender();
            *other = std::move(*sender);
            any().destroy_sender(sender);
            sender = other;
        }
    }
    test::verify(*buffer, model);
    any().destroy_sender(sender);
    any().destroy(buffer);
    any().destroy(copy);
    test::gWhere.clear();
}
#endif

int grow_in_another_library() {
    std::signal(SIGABRT, [](int) { std::_Exit(1); });  // CTest looks at the message, but not after a signal
    Buffer buffer;
    Model model{};
    // Small ones in the message, large ones in pieces of memory from both libraries.
    for (const std::uint32_t items : {2u, 100u, 5000u, 10u}) {
        const lib::XStatus status = buffer.edit([&](Message& unit) {
            side_a().grow(unit, items);
            side_b().grow(unit, 2 * items);
            side_a().grow(unit, items + 1);
        });
        side::fill(model, items);
        side::fill(model, 2 * items);
        side::fill(model, items + 1);
        EXPECT(status);
        test::verify(buffer, model);
    }
    return test::finish("test_libraries grow");
}

#if TEST_HEAP
int unload(const char* file) {
    Buffer buffer;
    Model model{};
    void* const library = dlopen(file, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(library != nullptr);
    // In a thread of its own: as long as a thread lives, the library stays because of its thread-local objects.
    std::thread([&] {
        const side::Functions side = reinterpret_cast<side::Functions (*)()>(dlsym(library, "side_a"))();
        EXPECT(side.change(buffer, 3));
        side.set_heap(true);
        EXPECT(side.change(buffer, 200));  // in the reserve, which is a part of the library
        side.set_heap(false);
    }).join();
    side::fill(model, 3);
    side::fill(model, 200);
    test::verify(buffer, model);
    EXPECT(dlclose(library) == 0);
    EXPECT_THAT(dlopen(file, RTLD_NOW | RTLD_NOLOAD) == nullptr, "the library is still there, so this tests nothing");
    for (std::uint32_t items = 1; items != 300; items += 13) {
        EXPECT(side::functions().change(buffer, items));
        side::fill(model, items);
    }
    test::verify(buffer, model);
    return test::finish("test_libraries unload");
}
#endif

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
#if TEST_HEAP
        if (argc > 2) {
            return unload(argv[2]);
        }
#endif
        (void)argv;
        return grow_in_another_library();
    }
    const std::vector<side::Functions> sides{side::functions(), side_a(), side_b()};
    each_with_each(sides);
#if TEST_HEAP
    reserves(sides);
#endif
#if TEST_WITH_DELTA
    deltas(sides);
#endif
    return test::finish("test_libraries");
}
