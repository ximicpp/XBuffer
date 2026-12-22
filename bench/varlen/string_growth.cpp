// Append costs for fixed and mixed input lengths. Use fresh and pre-grown
// strings. Exclude construction, reservation and verification from the timer.
#include "xbuffer.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace xbuffer;
struct Text { XString value; };
XBUFFER_RECORD(Text, value)
XBUFFER_REGISTER_SCHEMA_NAME(Text, "sample.growth.Text")
using B = XBuffer<Text>;
using Clock = std::chrono::steady_clock;
constexpr unsigned count = 128;
constexpr unsigned sizes[] = {1, 4, 8, 10, 15, 16, 17, 24, 31, 32, 33, 63};
using Pieces = std::array<std::string_view, count>;

static void check(bool ok) { if (!ok) std::abort(); }

template<bool Proxy>
static void measure(unsigned length, unsigned rounds, bool reserve, const Pieces& pieces, const std::string& expected) {
    unsigned long long ns = 0;
    for (unsigned i = 0; i <= rounds; ++i) {
        auto b = B::create(16384);
        const auto base = b.raw().data();
        auto& s = b.plain_root().value;
        if (reserve) s.reserve(expected.size());
        auto proxy = b.root().value();
        auto t = Clock::now();
        if constexpr (Proxy) {
            for (auto piece : pieces) check(proxy.append(piece));
        } else {
            for (auto piece : pieces) s.append(piece);
        }
        auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
        check(b.ok() && base == b.raw().data() && s.view() == expected && s.data()[s.size()] == '\0');
        if (i) ns += elapsed;
    }
    std::printf("%d,%d,%d,%u,%zu,%u,%llu\n", int(XBUFFER_NO_EXCEPTIONS), int(Proxy),
                int(reserve), length, expected.size(), rounds * count, ns);
}

int main(int argc, char** argv) {
    check(argc == 2);
    unsigned rounds = std::atoi(argv[1]);
    check(rounds > 0 && rounds <= 100000);
    std::string bytes(192, ' ');
    for (unsigned i = 0; i < bytes.size(); ++i) bytes[i] = char('!' + (i * 17) % 90);
    for (unsigned j = 0; j <= std::size(sizes); ++j) {
        unsigned n = j == std::size(sizes) ? 0 : sizes[j];
        Pieces pieces;
        std::string expected;
        for (unsigned k = 0; k < count; ++k) {
            pieces[k] = {bytes.data() + k, n ? n : sizes[(k * 7) % std::size(sizes)]};
            expected += pieces[k];
        }
        for (bool reserve : {false, true}) {
            measure<true>(n, rounds, reserve, pieces, expected);
            measure<false>(n, rounds, reserve, pieces, expected);
        }
    }
}
