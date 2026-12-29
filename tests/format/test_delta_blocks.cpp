// The body of a delta frame, include/xbuffer/ext/delta_blocks.hpp: the code for this processor and the one for any other write
// the same bytes and read them, and a distance that changes its sign takes as many bytes as one that does not. And the numbers
// of the blocks in delta.hpp, which are read in two ways.
#include <xbuffer/ext/delta.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

namespace {

using namespace xbuffer::image;
using Block = std::array<std::byte, DELTA_BLOCK>;

int gFailures = 0;
void expect(bool ok, const char* what, int round) {
    if (!ok && ++gFailures < 10) {
        std::printf("test_delta_blocks: %s, round %d\n", what, round);
    }
}

// Goes there and back in every way there is, and returns the bytes that `now` takes for a receiver that has `before`.
std::size_t exchange(const Block& before, const Block& now, int round) {
    const std::uint64_t masks = compare_words(now.data(), before.data(), DELTA_WORDS);
    expect(compare_blocks(now.data(), before.data()) == masks, "the comparisons disagree", round);
    expect((masks == 0) == (now == before), "a difference is lost, or there is none", round);
    if (masks == 0) {
        return 0;
    }
    constexpr std::size_t ROOM = 2 * DELTA_BLOCK + 16;
    constexpr std::byte NOT_WRITTEN{0xa5};
    std::array<std::byte, ROOM> plain, fast;
    plain.fill(NOT_WRITTEN);
    fast.fill(NOT_WRITTEN);
    const std::size_t size = packed_size(masks);
    const auto put = [&]<bool FAST>(std::array<std::byte, ROOM>& to, std::size_t room, std::bool_constant<FAST>) {
        expect(put_block<FAST>(to.data(), now.data(), masks) == to.data() + size, "another size", round);
        expect(std::all_of(to.begin() + static_cast<std::ptrdiff_t>(room), to.end(), [](std::byte b) { return b == NOT_WRITTEN; }),
               "written behind its room", round);
    };
    put(plain, size, std::false_type{});
    if (can_shuffle()) {
        put(fast, PUT_ROOM, std::bool_constant<HAS_SHUFFLE>{});
        expect(std::memcmp(plain.data(), fast.data(), size) == 0, "other bytes", round);
    }
    // The last bytes of a frame, which has at least 8 in front of them.
    std::array<std::byte, ROOM> frame{};
    std::byte* const from = frame.data() + ROOM - size;
    std::memcpy(from, plain.data(), size);
    const auto get = [&]<bool FAST>(std::bool_constant<FAST>) {
        Block block = before;
        expect(get_block<FAST>(block.data(), from, from + size) == from + size, "another end", round);
        expect(block == now, "another block arrives", round);
    };
    get(std::false_type{});
    if (can_shuffle()) {
        get(std::bool_constant<HAS_SHUFFLE>{});
    }
    return size;
}

using Random = std::mt19937_64;
std::uint64_t below(Random& random, std::uint64_t n) { return random() % n; }

std::uint64_t some_word(Random& random) {
    switch (below(random, 5)) {
        case 0: return random();
        case 1: return below(random, 300);
        case 2: return below(random, 100'000) - 50'000;                                       // a distance
        case 3: return (below(random, 100'000) - 50'000) << 32 | below(random, 30);           // a size and its first half
        default: return (below(random, 2) == 0 ? 0xffff'ffffu : 0u) | below(random, 30) << 32;  // the second half and a size
    }
}

void random_blocks() {
    Random random(1);
    for (int round = 0; round != 300'000; ++round) {
        alignas(16) Block before, now;
        const std::uint64_t unchanged = below(random, 9);
        for (std::size_t at = 0; at != DELTA_BLOCK; at += 8) {
            const std::uint64_t word = some_word(random);
            store_word(before.data() + at, word);
            store_word(now.data() + at, below(random, 8) < unchanged ? word : some_word(random));
        }
        exchange(before, now, round);
    }
}

// Each set of bytes that differ, and each part of it in all bits.
void every_mask() {
    int round = 0;
    for (std::uint32_t differ = 1; differ != 256; ++differ) {
        for (std::uint32_t inverted = differ;; inverted = (inverted - 1) & differ) {
            alignas(16) Block before{}, now{};
            for (std::uint32_t byte = 0; byte != 8; ++byte) {
                const std::size_t at = 8 * (differ % DELTA_WORDS) + byte;
                before[at] = static_cast<std::byte>(17 * byte);
                now[at] = before[at] ^ static_cast<std::byte>((inverted >> byte & 1) != 0 ? 0xff : (differ >> byte & 1) * 5);
            }
            const std::size_t size = exchange(before, now, ++round);
            expect(size <= 2 + static_cast<std::size_t>(std::popcount(differ)) + 1, "more than one byte in vain", round);
            if (inverted == 0) {
                break;
            }
        }
    }
}

// Heads of 12 bytes, as in a list of strings: the distance to the block, whose sign changes for all of them, and the size.
void changed_signs() {
    for (const std::int64_t distance : {200, 5'000, 32'000, 70'000, 5'000'000}) {
        alignas(16) Block before{}, now{}, same_sign{};
        for (std::size_t at = 0; at + 12 <= DELTA_BLOCK; at += 12) {
            const auto put = [at](Block& block, std::int64_t value) {
                std::array<std::byte, 8> bytes;
                store_word(bytes.data(), static_cast<std::uint64_t>(value));
                std::memcpy(block.data() + at, bytes.data(), 8);
                block[at + 8] = std::byte{20};
            };
            put(before, distance);
            put(now, -distance - 260);
            put(same_sign, 2 * distance + 260);
        }
        const std::size_t size = exchange(before, now, 0);
        const std::size_t otherwise = exchange(before, same_sign, 0);
        expect(size <= otherwise + 6, "the signs take bytes", static_cast<int>(distance));
    }
}

// Any bytes, with nothing behind them that could be read.
void numbers() {
    constexpr std::uint8_t LATER[][4] = {{0, 0, 0, 0},       {1, 0x80, 0, 0},          {0x7f, 0xff, 0xff, 0xff},
                                         {0x80, 1, 0, 0},    {0xff, 0x7f, 0x80, 0x80}, {0x80, 0x80, 0, 0},
                                         {0xff, 0xff, 1, 0}, {0xff, 0xff, 0x0f, 0},    {0xff, 0xff, 0x10, 0},
                                         {0xff, 0xff, 0x7f, 0}};
    for (std::size_t size = 0; size != 7; ++size) {
        std::vector<std::byte> bytes(size);
        for (std::uint32_t first = 0; first != 0x10000; ++first) {
            for (const auto& later : LATER) {
                for (std::size_t i = 0; i != size; ++i) {
                    bytes[i] = static_cast<std::byte>(i == 0 ? first : i == 1 ? first >> 8 : later[i - 2]);
                }
                // The definition: seven bits in each byte, the low ones first, 32 at most.
                std::uint64_t number = 0;
                std::size_t taken = 0;
                bool ok = false;
                while (!ok && taken != size && taken != 5) {
                    number |= static_cast<std::uint64_t>(bytes[taken] & std::byte{0x7f}) << 7 * taken;
                    ok = bytes[taken++] < std::byte{0x80};
                }
                ok = ok && number >> 32 == 0;
                for (const auto get : {&get_number, &get_number_of_random_width}) {
                    const std::byte* from = bytes.data();
                    std::uint32_t got = 0;
                    const bool found = get(from, bytes.data() + size, got);
                    expect(found == ok, "a number is taken or refused by mistake", static_cast<int>(first));
                    expect(!ok || (got == number && from == bytes.data() + taken), "another number", static_cast<int>(first));
                }
            }
        }
    }
}

}  // namespace

int main() {
    random_blocks();
    every_mask();
    changed_signs();
    numbers();
    std::puts(gFailures == 0 ? "test_delta_blocks: ok" : "test_delta_blocks: FAILED");
    return gFailures == 0 ? 0 : 1;
}
