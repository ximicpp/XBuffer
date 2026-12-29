// Threads: any number of them read one buffer, each changes its own, and buffers go from one to another. Then buffers that
// are changed while the program or a thread ends, after the library's own objects may be gone.
// ThreadSanitizer sees more than the comparisons here.
#include "verify.hpp"

#include <xbuffer/ext/changes.hpp>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Message = game::Unit<game::Lib>;
using Marked = game::Unit<game::Marked>;
using Model = game::Unit<game::Std>;
constexpr int THREADS = 4;

template <class In, class U>
void fill(In&& in, U& u, std::uint32_t items) {
    in[u.name] = "a name that is longer than its handle";
    in[u.items].clear();
    for (std::uint32_t i = 0; i != items; ++i) {
        auto& item = in[u.items].emplace_back();
        item.id = i;
        in[item.name] = "item number " + std::to_string(i);
        in[in[u.bag][i].name] = "in the bag: " + std::to_string(i);
    }
}

template <class F>
void in_threads(F f) {
    std::vector<std::thread> threads;
    for (int i = 0; i != THREADS; ++i) {
        threads.emplace_back(f, i);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
}

// The main thread reports what the others found.
std::atomic<int> gWrong{0};
void check(bool ok) { gWrong += !ok; }

template <class T>
void read_together() {
    lib::XBuffer<T> filled(test::LARGE_LIMIT), empty(test::LARGE_LIMIT);
    fill(filled, *filled, 50);
    Model model{};
    fill(game::Direct{}, model, 50);
    const std::string image = test::borrowed(filled);
    const test::Aligned aligned(image);
    const lib::XReceiver<lib::XLink::trusted> receiver(test::LARGE_LIMIT);
    const lib::XBytes shared = aligned.bytes();
    const lib::XBuffer<T>&a = filled, &b = empty;
    in_threads([&](int) {
        const checker::Value content = test::content_of(model), nothing = test::content_of(test::EMPTY<Model>);
        lib::XBuffer<T> own(test::LARGE_LIMIT);
        for (int i = 0; i != 20; ++i) {
            check(test::content_in(a) == content);
            check(test::content_in(b) == nothing);
            std::string first, second;
            check(bool(a.pack(first)) && bool(b.pack(second)));
            check(a.size_bytes() >= first.size() && b.pack_room() >= second.size());
            check(bool(receiver.load(own, shared)));
            const auto view = receiver.template view<T>(shared);
            check(view && view[view->items].size() == 50);
            check(bool(own.copy_from(a)));
            check(test::content_in(own) == content);
        }
    });
    EXPECT(gWrong == 0);
}

// Each thread changes its own buffers; then they go around, and every thread goes on with what another one has allocated.
template <class T>
void change_apart() {
    std::vector<lib::XBuffer<T>> buffers;
    for (int i = 0; i != THREADS; ++i) {
        buffers.emplace_back(test::LARGE_LIMIT);
    }
    for (int round = 0; round != 6; ++round) {
        in_threads([&](int i) {
            lib::XBuffer<T> own = std::move(buffers[static_cast<std::size_t>((i + round) % THREADS)]);
            for (int step = 0; step != 30; ++step) {
                auto&& steps = own[own->steps];
                steps.push_back(static_cast<std::uint16_t>(steps.size()));
                fill(own, *own, static_cast<std::uint32_t>(10 + step));
                own[own->bag][3] = {};   // a dropped record, which all threads count together
                fill(own, *own, static_cast<std::uint32_t>(10 + step));
                check(step % 10 != 0 || own.borrow());
            }
            buffers[static_cast<std::size_t>((i + round) % THREADS)] = std::move(own);
        });
    }
    EXPECT(gWrong == 0);
    Model model{};
    for (std::uint32_t round = 0; round != 6; ++round) {
        for (std::uint32_t step = 0; step != 30; ++step) {
            model.steps.push_back(static_cast<std::uint16_t>(model.steps.size()));
            fill(game::Direct{}, model, 10 + step);
        }
    }
    for (auto& buffer : buffers) {
        test::verify(buffer, model);
    }
}

// Two buffers with the same change number have the same bytes, or next() would leave out a change. A thread takes many numbers
// at a time from a counter of the process. All go to that counter twice here, and the numbers around it are compared.
void change_numbers() {
    constexpr std::uint32_t AT_A_TIME = 1u << lib::image::NUMBERS_BITS, NEAR = 100;
    std::vector<std::uint64_t> numbers[THREADS];
    in_threads([&](int i) {
        lib::XBuffer<Message> own;
        for (std::uint32_t n = 0; n != AT_A_TIME + NEAR; ++n) {
            *own;
            const std::uint64_t number = lib::image::change_of(lib::image::space_of(own));
            if (n < NEAR || n >= AT_A_TIME - NEAR) {
                numbers[i].push_back(number);
            }
        }
    });
    std::set<std::uint64_t> seen;
    std::size_t count = 0;
    for (const auto& each : numbers) {
        seen.insert(each.begin(), each.end());
        count += each.size();
    }
    EXPECT(count == THREADS * 3 * NEAR && seen.size() == count);
}

// Changes its buffer when it is destroyed, as a program does that saves its data at the end.
template <class T>
class Saver {
public:
    ~Saver() {
        if (!mStarted) {
            return;   // with MSVC every thread has all thread_local objects of the program, also those it does not use
        }
        fill(mBuffer, *mBuffer, 300);
        std::string message;
        const bool ok = mBuffer.pack(message) && mBuffer.borrow() && message.size() > 10000 &&
                        mBuffer[mBuffer->items].size() == 300 && mBuffer->level == 7;
        if (!ok) {
            std::fputs("test_threads: a buffer that is changed at the end is wrong\n", stderr);
            std::_Exit(1);
        }
    }
    void start() {
        fill(mBuffer, *mBuffer, 3);
        mBuffer->level = 7;
        mStarted = true;
    }

private:
    lib::XBuffer<T> mBuffer{test::LARGE_LIMIT};
    bool mStarted = false;
};

Saver<Message> gFirst;
Saver<Marked> gSecond;
thread_local Saver<Message> tFirst;
thread_local Saver<Marked> tSecond;

// With MinGW GCC before 16 the memory of a thread_local object is gone before its destructor runs: GCC bug 80816.
#if defined(__MINGW32__) && defined(__GNUC__) && !defined(__clang__) && __GNUC__ < 16
constexpr bool THREADS_END_WELL = false;
#else
constexpr bool THREADS_END_WELL = true;
#endif

}  // namespace

int main() {
    read_together<Message>();
    read_together<Marked>();
    change_apart<Message>();
    change_apart<Marked>();
    change_numbers();
    gFirst.start();
    gSecond.start();
    tFirst.start();
    tSecond.start();
    in_threads([](int i) {
        if (i % 2 == 0) {
            lib::XBuffer<Message> before;  // the library's own objects of the thread come first, and end last
            fill(before, *before, 100);
        }
        if constexpr (THREADS_END_WELL) {
            thread_local Saver<Message> third;
            third.start();
            tFirst.start();
            tSecond.start();
        }
    });
    return test::finish("test_threads");
}
