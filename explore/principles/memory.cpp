// What the memory itself costs, for a message of 16 KB unless it says something else: copies, first touches, the heap, a
// guess gone wrong, a word read too early, and the ways to find out what has changed.
#include "bench.hpp"

#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>

using namespace measure;
using std::size_t;
using std::uint32_t;
using std::uint64_t;

namespace {

void line(const char* name, double ns, const char* unit = "") {
    std::printf("%-66s%10.1f%11.0f %s\n", name, ns, ns / cycle(), unit);
}

char* pages(size_t bytes) {
    void* const at = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return at == MAP_FAILED ? nullptr : static_cast<char*>(at);
}

constexpr size_t MESSAGE = 16u << 10;
char* gArea = nullptr;
extern "C" void on_fault(int, siginfo_t* info, void*) {
    char* const page = reinterpret_cast<char*>(reinterpret_cast<uint64_t>(info->si_addr) & ~uint64_t{4095});
    mprotect(page, 4096, PROT_READ | PROT_WRITE);
}

void copies() {
    // Pairs of source and target of a set that fits into L1, L2, L3 or nothing.
    for (const size_t total : {size_t{32} << 10, size_t{1} << 20, size_t{64} << 20}) {
        const size_t bytes = std::min(MESSAGE, total / 2);
        char* const area = pages(total);
        std::memset(area, 1, total);
        const size_t count = total / bytes;
        std::mt19937 random(3);
        const double ns = time_of([&] {
            const size_t from = random() % count;
            const size_t to = (from + 1 + random() % (count - 1)) % count;
            std::memcpy(area + to * bytes, area + from * bytes, bytes);
            clobber();
        });
        std::string name = "copy 16 KB, messages in " + std::to_string(total >> 10) + " KB";
        std::printf("%-66s%10.1f%11.0f %.1f bytes in a cycle\n", name.c_str(), ns, ns / cycle(),
                    static_cast<double>(bytes) / (ns / cycle()));
        munmap(area, total);
    }
}

void first_touch() {
    constexpr size_t PAGES = 256;
    line("first touch of a new page, 4 KB", time_of([] {
        char* const area = pages(PAGES * 4096);
        for (size_t i = 0; i != PAGES; ++i) {
            area[i * 4096] = 1;
        }
        munmap(area, PAGES * 4096);
    }) / PAGES);
    line("malloc(16 KB), fill, free, from a heap that keeps its memory", time_of([] {
        char* const p = static_cast<char*>(std::malloc(MESSAGE));
        std::memset(p, 1, MESSAGE);
        keep(p);
        std::free(p);
    }));
    line("mmap(16 KB), fill, munmap", time_of([] {
        char* const p = pages(MESSAGE);
        std::memset(p, 1, MESSAGE);
        keep(p);
        munmap(p, MESSAGE);
    }));
}

void grow() {
    // A block of 1 MB becomes 2 MB: a copy, the page tables, or nothing because the addresses were kept free.
    constexpr size_t SIZE = 1u << 20;
    char* const from = pages(SIZE);
    std::memset(from, 1, SIZE);
    char* const to = pages(2 * SIZE);
    std::memset(to, 1, 2 * SIZE);
    line("1 MB grows to 2 MB: copy into memory that is there", time_of([&] {
        std::memcpy(to, from, SIZE);
        clobber();
    }));
    line("1 MB grows to 2 MB: copy into new memory", time_of([&] {
        char* const fresh = pages(2 * SIZE);
        std::memcpy(fresh, from, SIZE);
        clobber();
        munmap(fresh, 2 * SIZE);
    }));
    line("1 MB grows to 2 MB and back: mremap", time_of([&] {
        static char* at = [] {
            char* const p = pages(SIZE);
            std::memset(p, 1, SIZE);
            return p;
        }();
        at = static_cast<char*>(mremap(at, SIZE, 2 * SIZE, MREMAP_MAYMOVE));
        at = static_cast<char*>(mremap(at, 2 * SIZE, SIZE, MREMAP_MAYMOVE));
    }));
}

void processor() {
    std::vector<uint32_t> bits(1 << 16);
    std::mt19937 random(1);
    for (uint32_t& bit : bits) {
        bit = random() & 1;
    }
    size_t at = 0;
    const auto branches = [&](uint32_t mask) {
        return time_of([&, mask] {
            uint32_t sum = 0;
            for (int i = 0; i != 1000; ++i) {
                at = (at + 1) & 0xffff;
                if ((bits[at] & mask) != 0) {
                    asm volatile("add $3, %0" : "+r"(sum));
                } else {
                    asm volatile("xor $5, %0" : "+r"(sum));
                }
            }
            keep(sum);
        }) / 1000;
    };
    line("a branch that goes the wrong way", 2 * (branches(1) - branches(0)));
    alignas(64) static char place[64];
    const auto forward = [&](auto write) {
        return time_of([&] {
            uint64_t word = 1;
            for (int i = 0; i != 1000; ++i) {
                write(place, word);
                asm volatile("" : : : "memory");
                std::memcpy(&word, place, 8);
                asm volatile("add $1, %0" : "+r"(word));
            }
            keep(word);
        }) / 1000;
    };
    const double whole = forward([](char* p, uint64_t w) { std::memcpy(p, &w, 8); });
    const double halves = forward([](char* p, uint64_t w) {
        const uint32_t low = static_cast<uint32_t>(w), high = static_cast<uint32_t>(w >> 32);
        std::memcpy(p, &low, 4);
        asm volatile("" : : : "memory");
        std::memcpy(p + 4, &high, 4);
    });
    line("8 bytes read right after they were written as 8", whole);
    line("8 bytes read right after they were written as 4 and 4", halves);
}

void changes() {
    char* const now = pages(MESSAGE);
    char* const before = pages(MESSAGE);
    std::memset(now, 1, MESSAGE);
    std::memcpy(before, now, MESSAGE);
    line("compare 16 KB with the copy sent last", time_of([&] {
        clobber();
        keep(std::memcmp(now, before, MESSAGE));
    }));
    gArea = pages(MESSAGE);
    std::memset(gArea, 1, MESSAGE);
    struct sigaction action {};
    action.sa_sigaction = on_fault;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigaction(SIGSEGV, &action, nullptr);
    line("let the processor report a write: protect 16 KB, write to 1 page", time_of([&] {
        mprotect(gArea, MESSAGE, PROT_READ);
        gArea[100] = 2;
        clobber();
    }));
    line("the same, write to all 4 pages", time_of([&] {
        mprotect(gArea, MESSAGE, PROT_READ);
        for (size_t i = 0; i != 4; ++i) {
            gArea[i * 4096] = 2;
        }
        clobber();
    }));
    action.sa_flags = 0;
    action.sa_handler = SIG_DFL;
    sigaction(SIGSEGV, &action, nullptr);
}

void sending() {
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, ends) != 0) {
        return;
    }
    const int size = 1 << 20;
    setsockopt(ends[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
    static char message[MESSAGE], other[MESSAGE];
    const auto receive = [&] {
        for (size_t got = 0; got != MESSAGE;) {
            const ssize_t n = read(ends[1], other, MESSAGE);
            if (n <= 0) {
                std::exit(1);
            }
            got += static_cast<size_t>(n);
        }
    };
    const auto send_in = [&](size_t parts) {
        return time_of([&, parts] {
            std::vector<iovec> list(parts);
            for (size_t i = 0; i != parts; ++i) {
                list[i] = {message + i * (MESSAGE / parts), MESSAGE / parts};
            }
            if (writev(ends[0], list.data(), static_cast<int>(parts)) != static_cast<ssize_t>(MESSAGE)) {
                std::exit(1);
            }
            receive();
        });
    };
    line("16 KB through a local socket, as one piece", send_in(1));
    line("16 KB through a local socket, in 8 pieces", send_in(8));
    line("16 KB through a local socket, in 128 pieces", send_in(128));
    line("a system call that does nothing", time_of([] { keep(getppid()); }));
}

}  // namespace

int main() {
    std::printf("%-66s%10s%11s\n", "", "ns", "cycles");
    copies();
    first_touch();
    grow();
    processor();
    changes();
    sending();
}
