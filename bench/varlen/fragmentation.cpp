// Compile unchanged with G5 and G8. Each row describes one prefix of
// successful writes. No retries, pre-reserve of field data or relayout.
#include "xbuffer.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace xbuffer;
using U = std::uint32_t;
struct Row { U id{}; XVector<U> values; XString a, b, c, d; };
struct Many { XVector<XString> text; };
struct Arrays { XVector<U> a, b, c, d; };
XBUFFER_RECORD(Row, id, values, a, b, c, d)
XBUFFER_REGISTER_SCHEMA_NAME(Row, "evaluation.Row")
XBUFFER_RECORD(Many, text)
XBUFFER_REGISTER_SCHEMA_NAME(Many, "fragment.Many")
XBUFFER_RECORD(Arrays, a, b, c, d)
XBUFFER_REGISTER_SCHEMA_NAME(Arrays, "fragment.Arrays")

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); std::exit(2); } } while (0)

struct Trace {
    U limit, fields, chunk, pattern;
    U lengths[16]{}, moves = 0, copied = 0, live = 0, extensions = 0;
    template<class B> void record(B& b, U step, U i, U bytes, bool moved, bool grew, bool stop) {
        if (!stop) {
            if (lengths[i] && moved) {
                ++moves;
                // assign reads its entire input even without moving. Only
                // append / push copy an old prefix to the new allocation.
                if (pattern != 3) copied += lengths[i];
            }
            if (grew && !moved) ++extensions;
            live += bytes;
            lengths[i] += bytes;
        }
        if (!stop && !grew && step != 612 && step != 259) return;
        auto& raw = b.raw();
        U biggest = 0;
        raw.for_each_free_block([&](auto h) { biggest = (std::max)(biggest, U(h.bytes)); });
        std::printf("%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", limit, fields, chunk, pattern,
                    step, live, moves, copied, extensions, raw.arena()->used_end, raw.arena()->free_bytes,
                    biggest, U(raw.get_size()), unsigned(stop));
    }
};

template<class T> void strings(Trace t, U reserve_hot = 0) {
    auto b = XBuffer<T>::create(256, stable(t.limit));
    auto r = b.root();
    if constexpr (std::is_same_v<T, Many>) {
        CHECK(r.text().reserve(t.fields));
        for (U k = 0; k < t.fields; ++k) CHECK(r.text().emplace_back().valid());
        if (reserve_hot) CHECK(b.edit([&](T& row) { row.text[0].reserve(reserve_hot); }));
    }
    auto& p = b.plain_root();
    const auto base = b.raw().data();
    const auto epoch = b.raw().epoch();
    U seed = 6478;
    const auto next = [&]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    std::string inputs[16];
    for (U k = 0; k < t.fields; ++k) inputs[k].assign(t.pattern == 3 ? t.limit : 2 * t.chunk, char('a' + k));
    const auto field = [&](U i) -> const XString& {
        if constexpr (std::is_same_v<T, Row>) {
            const XString* a[] = {&p.a, &p.b, &p.c, &p.d};
            return *a[i];
        } else return p.text[i];
    };
    for (U j = 0;; ++j) {
        const auto period = t.pattern >= 5 ? t.pattern - 3u : 5u;
        const U i = t.pattern == 1 || t.pattern >= 5 ? (j % period ? 0 : 1 + (j / period) % (t.fields - 1))
                                  : t.pattern == 2 ? next() % t.fields : j % t.fields;
        const U bytes = t.pattern == 2 ? 1 + next() % (2 * t.chunk) : t.chunk;
        auto& s = field(i);
        const auto prev = s.data();
        const auto cap = s.capacity();
        const auto arg = std::string_view(inputs[i]).substr(0, bytes + (t.pattern == 3 ? s.size() : 0));
        const auto write = [&](auto proxy) { return t.pattern == 3 ? proxy.assign(arg) : proxy.append(arg); };
        bool ok;
        if constexpr (std::is_same_v<T, Row>) {
            decltype(r.a()) fields[] = {r.a(), r.b(), r.c(), r.d()};
            ok = write(fields[i]);
        } else ok = write(r.text()[i]);
        CHECK(b.raw().data() == base && b.raw().epoch() == epoch && b.raw().arena()->used_end <= t.limit);
        t.record(b, j + unsigned(ok), i, bytes, s.data() != prev, s.capacity() != cap, !ok);
        if (!ok) {
            CHECK(b.error() == XErrc::capacity_exceeded && s.data() == prev && s.capacity() == cap);
            break;
        }
    }
    b.clear_error();
    for (U i = 0; i < t.fields; ++i) CHECK(field(i).view() == std::string(t.lengths[i], char('a' + i)));
    CHECK(b.try_save_verified());
}

void vectors(Trace t) {
    auto b = XBuffer<Arrays>::create(256, stable(t.limit));
    auto root = b.root();
    decltype(root.a()) fields[] = {root.a(), root.b(), root.c(), root.d()};
    auto& p = b.plain_root();
    const auto base = b.raw().data();
    const auto epoch = b.raw().epoch();
    const XVector<U>* a[] = {&p.a, &p.b, &p.c, &p.d};
    for (U j = 0;; ++j) {
        const U i = j % t.fields;
        const auto& v = *a[i];
        const auto prev = v.data();
        const auto cap = v.capacity();
        const bool ok = fields[i].push_back(j);
        CHECK(b.raw().data() == base && b.raw().epoch() == epoch);
        t.record(b, j + unsigned(ok), i, sizeof(U), v.data() != prev, v.capacity() != cap, !ok);
        if (!ok) {
            CHECK(b.error() == XErrc::capacity_exceeded && v.data() == prev && v.capacity() == cap);
            break;
        }
    }
    b.clear_error();
    for (U i = 0; i < t.fields; ++i) {
        CHECK(a[i]->size() * sizeof(U) == t.lengths[i]);
        for (U k = 0; k < a[i]->size(); ++k) CHECK((*a[i])[k] == k * t.fields + i);
    }
    CHECK(b.try_save_verified());
}

template<std::size_t L, std::size_t N, std::size_t C>
void sweep(const U (&limits)[L], const U (&counts)[N], const U (&chunks)[C]) {
    for (U limit : limits) {
        for (U n : counts) {
            for (U c : chunks) {
                for (U pattern : {0u, 1u, 2u, 3u}) {
                    if (pattern == 1 && n == 1) continue;
                    if (n <= 4) strings<Row>({limit, n, c, pattern});
                    else strings<Many>({limit, n, c, pattern});
                }
            }
            if (n <= 4) vectors({limit, n, 4, 4});
        }
    }
}

int main(int argc, char** argv) {
    std::puts("limit,fields,chunk,pattern,step,live,moves,copied,extensions,used,holes,biggest,logical,stop");
    if (argc == 2 && std::string_view(argv[1]) == "planned") {
        // Separate sensitivity check. The first 1,280 writes include
        // 1,024 hot writes. Only this one field gets a length estimate.
        strings<Many>({49152, 9, 31, 1}, 1024 * 31);
    } else if (argc == 2 && std::string_view(argv[1]) == "skew") {
        // Cases not in the original tuning matrix. 5..24 denote one
        // secondary write per (pattern - 3) operations. Exercise the
        // same vector-of-strings shape even for two and four fields.
        for (auto limit : {12288u, 32768u, 57344u, 81920u, 155648u})
            for (auto fields : {2u, 4u, 7u, 10u, 14u})
                for (auto chunk : {17u, 33u, 53u, 89u, 192u, 337u})
                    for (auto pattern : {5u, 6u, 7u, 8u, 9u, 11u, 13u, 23u, 2u, 0u})
                        strings<Many>({limit, fields, chunk, pattern});
    } else if (argc == 2 && std::string_view(argv[1]) == "audit") {
        // Supplemental grid selected after freezing the policy.
        for (auto limit : {16384u, 20480u, 40960u, 53248u, 77824u, 102400u, 188416u})
            for (auto fields : {3u, 8u, 11u, 15u})
                for (auto chunk : {13u, 23u, 39u, 49u, 83u, 147u, 203u, 289u})
                    for (auto pattern : {0u, 2u, 5u, 7u, 8u, 10u, 12u, 17u})
                        strings<Many>({limit, fields, chunk, pattern});
    } else if (argc == 2 && std::string_view(argv[1]) == "extra") {
        sweep({6144, 24576, 49152, 98304, 131072, 393216}, {2, 3, 4, 5, 6, 9, 13, 15, 16},
              {31, 71, 129, 224, 521});
    } else {
        CHECK(argc == 1);
        sweep({4096, 16384, 65536, 262144}, {1, 2, 3, 4, 8, 16}, {16, 64, 127, 256});
    }
}
