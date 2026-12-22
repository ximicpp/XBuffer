// Instruction counts of XSegVector against XVector (callgrind; cloud x86-64
// counts, no wall clock). One case per run:
//
//   valgrind --tool=callgrind --collect-atstart=no --callgrind-out-file=/dev/null \
//       ./seg_vector_ir <case> <n>
//
// Cases (<c> is vec or seg; u32 elements unless named rec12, 12-byte records):
//   push.<c>         n proxy push_back from an empty container (buffer growth included)
//   push_direct.<c>  n push_back on the container itself
//   push_rec12.<c>   n proxy push_back of 12-byte records
//   push_nb.<c>      push, with a neighbour after the container: a vector of
//                    12-byte records that grows by one every 64 appends (also
//                    counted, the same for both), so the container is not the
//                    payload's last block
//   get.<c>          n proxy get(i), i ascending, on n elements
//   set.<c>          n proxy set(i, x)
//   index.<c>        n reads v[i] on the container, i in a scrambled order
//   chunk.<c>        sum of n elements: the vector's data() loop, the segmented
//                    vector's for_each_chunk with the same inner loop
//   iter.<c>         sum of n elements with a range for
//   index_model.pow2 / index_model.div   model only: element i through a
//                    directory of 1024- or 341-element extents (shift and mask
//                    against a division by a constant), for the choice of E
//   copied.<c>       not for callgrind: element bytes moved by growth while appending
//                    n elements, and the payload bytes used at the end
//
// The collected region is printed as "Ir/op" by run_seg_vector_ir.sh.
#include "xbuffer.hpp"

#include <valgrind/callgrind.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace segbench {
struct Rec12 {
    std::uint32_t a{}, b{}, c{};
};
struct Root {
    xbuffer::XVector<std::uint32_t> vec;
    xbuffer::XSegVector<std::uint32_t> seg;
    xbuffer::XVector<Rec12> vec12;
    xbuffer::XSegVector<Rec12> seg12;
};
} // namespace segbench
XBUFFER_RECORD(segbench::Rec12, a, b, c)
XBUFFER_RECORD(segbench::Root, vec, seg, vec12, seg12)
XBUFFER_REGISTER_SCHEMA_NAME(segbench::Root, "bench.seg_vector_ir.Root")

namespace {
using segbench::Rec12;
using segbench::Root;
using Buffer = xbuffer::XBuffer<Root>;

volatile std::uint64_t sink;

Buffer fresh() {
    return Buffer::create(4096, xbuffer::XUntypedBuffer::maximum_capacity(std::size_t(1) << 30)
                                    .with_growth(xbuffer::XGrowPolicy::Automatic));
}

template <class F>
XBUFFER_DETAIL_NOINLINE void measured(F&& f) {
    CALLGRIND_TOGGLE_COLLECT;
    f();
    CALLGRIND_TOGGLE_COLLECT;
}

template <bool Seg>
void fill(Buffer& b, std::uint32_t n) {
    auto r = b.root();
    if constexpr (Seg) {
        auto v = r.seg();
        for (std::uint32_t i = 0; i < n; ++i) (void)v.push_back(i * 2654435761u);
    } else {
        auto v = r.vec();
        for (std::uint32_t i = 0; i < n; ++i) (void)v.push_back(i * 2654435761u);
    }
}

template <bool Seg>
XBUFFER_DETAIL_NOINLINE void push(Buffer& b, std::uint32_t n) {
    fill<Seg>(b, n);
}
template <bool Seg>
XBUFFER_DETAIL_NOINLINE void push_direct(Root& r, std::uint32_t n) {
    if constexpr (Seg) {
        for (std::uint32_t i = 0; i < n; ++i) r.seg.push_back(i * 2654435761u);
    } else {
        for (std::uint32_t i = 0; i < n; ++i) r.vec.push_back(i * 2654435761u);
    }
}
template <bool Seg>
XBUFFER_DETAIL_NOINLINE void push_nb(Buffer& b, std::uint32_t n) {
    auto r = b.root();
    auto nb = r.vec12();
    if constexpr (Seg) {
        auto v = r.seg();
        for (std::uint32_t i = 0; i < n; ++i) {
            (void)v.push_back(i * 2654435761u);
            if ((i & 63u) == 0) (void)nb.push_back(Rec12{i, i, i});
        }
    } else {
        auto v = r.vec();
        for (std::uint32_t i = 0; i < n; ++i) {
            (void)v.push_back(i * 2654435761u);
            if ((i & 63u) == 0) (void)nb.push_back(Rec12{i, i, i});
        }
    }
}
template <bool Seg>
XBUFFER_DETAIL_NOINLINE void push_rec12(Buffer& b, std::uint32_t n) {
    auto r = b.root();
    if constexpr (Seg) {
        auto v = r.seg12();
        for (std::uint32_t i = 0; i < n; ++i) (void)v.push_back(Rec12{i, i + 1, i + 2});
    } else {
        auto v = r.vec12();
        for (std::uint32_t i = 0; i < n; ++i) (void)v.push_back(Rec12{i, i + 1, i + 2});
    }
}
template <bool Seg>
XBUFFER_DETAIL_NOINLINE std::uint64_t op_get(Buffer& b, std::uint32_t n) {
    std::uint64_t s = 0;
    if constexpr (Seg) {
        auto v = b.root().seg();
        for (std::uint32_t i = 0; i < n; ++i) s += v.get(i);
    } else {
        auto v = b.root().vec();
        for (std::uint32_t i = 0; i < n; ++i) s += v.get(i);
    }
    return s;
}
template <bool Seg>
XBUFFER_DETAIL_NOINLINE void op_set(Buffer& b, std::uint32_t n) {
    if constexpr (Seg) {
        auto v = b.root().seg();
        for (std::uint32_t i = 0; i < n; ++i) (void)v.set(i, i ^ 0x5a5a5a5au);
    } else {
        auto v = b.root().vec();
        for (std::uint32_t i = 0; i < n; ++i) (void)v.set(i, i ^ 0x5a5a5a5au);
    }
}
// A fixed odd stride over a power-of-two count visits every index once.
template <bool Seg>
XBUFFER_DETAIL_NOINLINE std::uint64_t op_index(const Root& r, std::uint32_t n) {
    std::uint64_t s = 0;
    const std::uint32_t mask = n - 1u;
    std::uint32_t i = 0;
    for (std::uint32_t k = 0; k < n; ++k) {
        if constexpr (Seg) s += r.seg[i];
        else s += r.vec[i];
        i = (i + 40503u) & mask;
    }
    return s;
}
template <bool Seg>
XBUFFER_DETAIL_NOINLINE std::uint64_t chunk(Root& r) {
    std::uint64_t s = 0;
    if constexpr (Seg) {
        r.seg.for_each_chunk([&](std::span<std::uint32_t> run) {
            for (const std::uint32_t x : run) s += x;
        });
    } else {
        const std::uint32_t* p = r.vec.data();
        const std::uint32_t n = r.vec.size();
        for (std::uint32_t i = 0; i < n; ++i) s += p[i];
    }
    return s;
}
template <bool Seg>
XBUFFER_DETAIL_NOINLINE std::uint64_t iter(const Root& r) {
    std::uint64_t s = 0;
    if constexpr (Seg) {
        for (const std::uint32_t x : r.seg) s += x;
    } else {
        for (const std::uint32_t x : r.vec) s += x;
    }
    return s;
}

// Model of the index path for the choice of E (design item 1): a directory
// of self-relative entries to extents of E elements, E a power of two (shift
// and mask) or not (a division by a constant).
template <std::uint32_t E>
XBUFFER_DETAIL_NOINLINE std::uint64_t index_model(const std::int32_t* dir, std::uint32_t n) {
    std::uint64_t s = 0;
    const std::uint32_t mask = n - 1u;
    std::uint32_t i = 0;
    for (std::uint32_t k = 0; k < n; ++k) {
        const std::int32_t* entry = dir + 1 + i / E;
        const auto* ext = reinterpret_cast<const std::uint32_t*>(reinterpret_cast<const char*>(entry) + *entry);
        s += ext[i % E];
        i = (i + 40503u) & mask;
    }
    return s;
}
template <std::uint32_t E>
std::uint64_t run_index_model(std::uint32_t n) {
    const std::uint32_t extents = (n + E - 1u) / E;
    // Directory and extents in one host block, entries relative to themselves.
    std::vector<char> mem(std::size_t(extents + 1u) * 4u + std::size_t(extents) * E * 4u + 64u);
    auto* dir = reinterpret_cast<std::int32_t*>(mem.data());
    char* ext0 = mem.data() + ((std::size_t(extents + 1u) * 4u + 7u) & ~std::size_t(7));
    dir[0] = static_cast<std::int32_t>(extents);
    for (std::uint32_t k = 0; k < extents; ++k) {
        char* ext = ext0 + std::size_t(k) * E * 4u;
        dir[1 + k] = static_cast<std::int32_t>(ext - reinterpret_cast<char*>(dir + 1 + k));
        for (std::uint32_t j = 0; j < E; ++j) reinterpret_cast<std::uint32_t*>(ext)[j] = k * E + j;
    }
    std::uint64_t s = 0;
    measured([&] { s = index_model<E>(dir, n); });
    return s;
}

// Bytes moved by growth: element 0 changing address moves the elements
// held then.
template <bool Seg>
void copied(std::uint32_t n, bool neighbour) {
    // With a neighbour, a vector of 12-byte records after it grows by one
    // record every 8 appends, so the container is not always the
    // payload's last block (growth at the tail extends in place).
    Buffer b = fresh();
    auto& r = b.raw().root<Root>();
    std::uint64_t moved = 0;
    const void* first = nullptr;
    for (std::uint32_t i = 0; i < n; ++i) {
        if constexpr (Seg) r.seg.push_back(i);
        else r.vec.push_back(i);
        if (neighbour && i % 8 == 0) r.vec12.push_back(Rec12{i, i, i});
        const void* now = Seg ? static_cast<const void*>(&r.seg[0]) : static_cast<const void*>(&r.vec[0]);
        if (first && now != first) moved += std::uint64_t(i) * sizeof(std::uint32_t);
        first = now;
    }
    std::printf("copied %s n=%u%s: %llu element bytes moved by growth, %u payload bytes used\n", Seg ? "seg" : "vec",
                n, neighbour ? " (growing neighbour)" : "", (unsigned long long)moved,
                static_cast<unsigned>(b.raw().arena()->used_end));
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: seg_vector_ir <case> <n>\n");
        return 2;
    }
    const std::string c = argv[1];
    const auto n = static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 10));
    const bool seg = c.size() > 4 && c.compare(c.size() - 4, 4, ".seg") == 0;
    const std::string op = c.substr(0, c.rfind('.'));
    std::uint64_t s = 0;
    if (op == "push") {
        Buffer b = fresh();
        measured([&] { seg ? push<true>(b, n) : push<false>(b, n); });
    } else if (op == "push_nb") {
        Buffer b = fresh();
        measured([&] { seg ? push_nb<true>(b, n) : push_nb<false>(b, n); });
    } else if (op == "push_direct") {
        Buffer b = fresh();
        auto& r = b.raw().root<Root>();
        measured([&] { seg ? push_direct<true>(r, n) : push_direct<false>(r, n); });
    } else if (op == "push_rec12") {
        Buffer b = fresh();
        measured([&] { seg ? push_rec12<true>(b, n) : push_rec12<false>(b, n); });
    } else if (op == "get" || op == "set" || op == "index" || op == "chunk" || op == "iter") {
        Buffer b = fresh();
        seg ? fill<true>(b, n) : fill<false>(b, n);
        auto& r = b.raw().root<Root>();
        if (op == "get") measured([&] { s = seg ? op_get<true>(b, n) : op_get<false>(b, n); });
        if (op == "set") measured([&] { seg ? op_set<true>(b, n) : op_set<false>(b, n); });
        if (op == "index") measured([&] { s = seg ? op_index<true>(r, n) : op_index<false>(r, n); });
        if (op == "chunk") measured([&] { s = seg ? chunk<true>(r) : chunk<false>(r); });
        if (op == "iter") measured([&] { s = seg ? iter<true>(r) : iter<false>(r); });
    } else if (c == "index_model.pow2") {
        s = run_index_model<1024>(n);
    } else if (c == "index_model.div") {
        s = run_index_model<341>(n);
    } else if (op == "copied") {
        for (const bool neighbour : {false, true}) seg ? copied<true>(n, neighbour) : copied<false>(n, neighbour);
    } else {
        std::fprintf(stderr, "unknown case %s\n", c.c_str());
        return 2;
    }
    sink = s;
    return 0;
}
