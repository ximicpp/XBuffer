// What it costs to follow a reference, for each way to write one down, and what each one costs when things move.
//
//   chain     every step needs the one before it: the latency
//   stream    the references lie side by side, as in a list of records: the throughput
#include "bench.hpp"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <numeric>
#include <random>
#include <string>

using namespace measure;
using std::byte;
using std::uint32_t;
using std::uint64_t;

namespace {

constexpr std::size_t REGION = std::size_t{1} << 26;   // the alignment of the memory, for `aligned`
constexpr std::size_t NODE = 64;

template <class T>
inline T load(const byte* at) {
    T value;
    std::memcpy(&value, at, sizeof(T));
    return value;
}
template <class T>
inline void store(byte* at, T value) {
    std::memcpy(at, &value, sizeof(T));
}

// Each representation writes the reference from the field at `from` to `to`, and follows it. `base` is where the message
// starts; those that do not take it from the caller do not use it. The two low bits are a state, as in the library.
struct Pointer {   // an address
    static constexpr const char* NAME = "address";
    static void set(byte* from, byte* to, byte*, byte*) { store(from, to); }
    static byte* get(const byte* from, byte*, byte*) { return load<byte*>(from); }
};
struct Self {   // the distance from the field, with two bits of state: the library's
    static constexpr const char* NAME = "distance from itself, 64 bits";
    static void set(byte* from, byte* to, byte*, byte*) { store(from, static_cast<uint64_t>(to - from) | 1); }
    static byte* get(const byte* from, byte*, byte*) {
        return reinterpret_cast<byte*>((reinterpret_cast<uint64_t>(from) + load<uint64_t>(from)) & ~uint64_t{3});
    }
};
struct Self32 {
    static constexpr const char* NAME = "distance from itself, 32 bits";
    static void set(byte* from, byte* to, byte*, byte*) { store(from, static_cast<std::int32_t>(to - from)); }
    static byte* get(const byte* from, byte*, byte*) { return const_cast<byte*>(from) + load<std::int32_t>(from); }
};
struct Offset {   // from the start of the message, which the caller has in a register
    static constexpr const char* NAME = "offset, base in a register";
    static void set(byte* from, byte* to, byte* base, byte*) { store(from, static_cast<uint32_t>(to - base)); }
    static byte* get(const byte* from, byte* base, byte*) { return base + load<uint32_t>(from); }
};
struct Aligned {   // from the start of the message, which is a multiple of a power of two: the field's own address has it
    static constexpr const char* NAME = "offset, base from the address";
    static void set(byte* from, byte* to, byte* base, byte*) { store(from, static_cast<uint32_t>(to - base)); }
    static byte* get(const byte* from, byte*, byte*) {
        return reinterpret_cast<byte*>(reinterpret_cast<uint64_t>(from) & ~(REGION - 1)) + load<uint32_t>(from);
    }
};
inline thread_local byte* current_base = nullptr;
struct Thread {   // from the start of the message, which the thread knows
    static constexpr const char* NAME = "offset, base from the thread";
    static void set(byte* from, byte* to, byte* base, byte*) { store(from, static_cast<uint32_t>(to - base)); }
    static byte* get(const byte* from, byte*, byte*) {
        clobber();   // a program does other things between two steps
        return current_base + load<uint32_t>(from);
    }
};
struct Slot {   // the number of a place in a directory at the start of the message
    static constexpr const char* NAME = "slot in a directory";
    static void set(byte* from, byte* to, byte* base, byte* directory) {
        const uint32_t slot = static_cast<uint32_t>((to - base) / NODE);
        store(from, slot);
        store(directory + 4 * std::size_t{slot}, static_cast<uint32_t>(to - base));
    }
    static byte* get(const byte* from, byte* base, byte* directory) {
        return base + load<uint32_t>(directory + 4 * std::size_t{load<uint32_t>(from)});
    }
};

struct Memory {
    explicit Memory(std::size_t nodes) : count(nodes) {
        base = static_cast<byte*>(std::aligned_alloc(REGION, REGION));
        std::memset(base, 0, nodes * NODE);
        directory = static_cast<byte*>(std::aligned_alloc(4096, (nodes * 4 + 4095) & ~std::size_t{4095}));
        order.resize(nodes);
        std::iota(order.begin(), order.end(), 0u);
        std::shuffle(order.begin(), order.end(), std::mt19937(7));
    }
    ~Memory() {
        std::free(base);
        std::free(directory);
    }
    byte* node(std::size_t i) const { return base + order[i % count] * NODE; }

    std::size_t count;
    byte* base;
    byte* directory;
    std::vector<uint32_t> order;
};

template <class R>
double chain(Memory& memory) {
    for (std::size_t i = 0; i != memory.count; ++i) {
        R::set(memory.node(i) + 8, memory.node(i + 1) + 8, memory.base, memory.directory);
    }
    current_base = memory.base;
    byte* at = memory.node(0) + 8;
    byte* const base = memory.base;
    byte* const directory = memory.directory;
    keep(base);
    const std::size_t steps = std::max<std::size_t>(1024, std::min<std::size_t>(memory.count, 200'000));
    const double ns = time_of([&] {
        for (std::size_t i = 0; i != steps; ++i) {
            at = R::get(at, base, directory);
        }
        keep(at);
    });
    return ns / static_cast<double>(steps);
}

// 1,000 references side by side, each to a node with a number. The sum of the numbers.
template <class R>
double stream(Memory& memory) {
    constexpr std::size_t COUNT = 1000;
    byte* const list = memory.base + (memory.count - COUNT * 12 / NODE - 1) * NODE;   // the last nodes hold the list
    for (std::size_t i = 0; i != COUNT; ++i) {
        byte* const to = memory.base + (i * 7919 % 200) * NODE;
        R::set(list + 12 * i, to, memory.base, memory.directory);
    }
    current_base = memory.base;
    byte* const base = memory.base;
    byte* const directory = memory.directory;
    return time_of([&] {
        uint32_t sum = 0;
        for (std::size_t i = 0; i != COUNT; ++i) {
            sum += load<uint32_t>(R::get(list + 12 * i, base, directory) + 32);
        }
        keep(sum);
    }) / COUNT;
}

template <class R>
void row(Memory& small, Memory& middle, Memory& large) {
    const double one = cycle();
    std::printf("%-34s", R::NAME);
    for (Memory* memory : {&small, &middle, &large}) {
        std::printf("%9.1f", chain<R>(*memory) / one);
    }
    std::printf("%10.2f\n", stream<R>(middle) / one);
}

}  // namespace

int main() {
    std::printf("a cycle takes %.3f ns\n\ncycles per step%19s%9s%9s%9s%10s\n", cycle(), "", "16 KB", "512 KB", "32 MB", "stream");
    Memory small(256), middle(8192), large(std::size_t{1} << 19);
    row<Pointer>(small, middle, large);
    row<Self>(small, middle, large);
    row<Self32>(small, middle, large);
    row<Offset>(small, middle, large);
    row<Aligned>(small, middle, large);
    row<Thread>(small, middle, large);
    row<Slot>(small, middle, large);
}
