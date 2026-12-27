// What it costs to take one record out of the middle of a sorted list and to put it back, for each way to refer to what lies
// below a record. The records have 64 bytes: a key, some numbers, and three container heads of 12 bytes.
//
//   the records move, and the bytes are enough      addresses, offsets from the start, slots
//   the records move, and each head has to change   distances from the head itself; one by one, or eight at a time
//   the records stay                                an index of places; with a copy of the keys beside it
#include "bench.hpp"

#include <cstring>
#include <numeric>
#include <random>

#if defined(__x86_64__)
#include <immintrin.h>
#endif

using namespace measure;
using std::size_t;
using std::uint32_t;
using std::uint64_t;

namespace {

struct Head {
    uint32_t low, high, size;
};
struct Record {
    uint32_t key;
    uint32_t numbers[6];
    Head heads[3];
};
static_assert(sizeof(Record) == 64);

inline uint64_t word_of(const Head& head) {
    uint64_t word;
    std::memcpy(&word, &head, 8);
    return word;
}
inline void set_word(Head& head, uint64_t word) { std::memcpy(&head, &word, 8); }

// The loop of the library: the words are read in the old place and stored behind the copy of the record.
template <int STEP>
[[gnu::noinline]] void move_one_by_one(Record* from, size_t count) {
    constexpr std::int64_t MOVED = STEP * static_cast<std::int64_t>(sizeof(Record));
    for (; count != 0; --count, from -= STEP) {
        uint64_t words[3];
        for (int i = 0; i != 3; ++i) {
            const uint64_t word = word_of(from->heads[i]);
            words[i] = word - (static_cast<uint64_t>(MOVED) & (0 - (word & 1)));
        }
        std::memcpy(from + STEP, from, sizeof(Record));
        for (int i = 0; i != 3; ++i) {
            set_word(from[STEP].heads[i], words[i]);
        }
    }
}

#if defined(__x86_64__)
// If the distance had 32 bits: all fields of a record in two vectors, and only those that are the low word of a head and
// say that they have a block change.
template <int STEP>
[[gnu::noinline, gnu::target("avx2")]] void move_in_vectors(Record* from, size_t count) {
    const __m256i moved = _mm256_set1_epi32(STEP * static_cast<int>(sizeof(Record)));
    alignas(32) static constexpr uint32_t IS_HEAD[16]{0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0};
    const __m256i first = _mm256_load_si256(reinterpret_cast<const __m256i*>(IS_HEAD));
    const __m256i second = _mm256_load_si256(reinterpret_cast<const __m256i*>(IS_HEAD + 8));
    const auto follow = [&](__m256i v, __m256i heads) __attribute__((target("avx2"), always_inline)) {
        const __m256i yes = _mm256_sub_epi32(_mm256_setzero_si256(), _mm256_and_si256(v, heads));
        return _mm256_sub_epi32(v, _mm256_and_si256(yes, moved));
    };
    for (; count != 0; --count, from -= STEP) {
        const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(from));
        const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(from) + 1);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(from + STEP), follow(a, first));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(from + STEP) + 1, follow(b, second));
    }
}
#endif

// Which record of `count` goes and comes back; the middle on average.
struct Turns {
    size_t count;
    size_t next = 0;
    size_t operator()() { return (next = next * 5 + 12345) / 16 % count; }
};

void run(size_t count) {
    std::vector<Record> records(count + 1);
    for (size_t i = 0; i != count; ++i) {
        records[i].key = static_cast<uint32_t>(i * 3);
        for (Head& head : records[i].heads) {
            set_word(head, 4096 * (i % 2 + 1) + (i % 3 != 0));
        }
    }
    std::vector<uint32_t> places(count + 1), keys(count + 1);
    std::iota(places.begin(), places.end(), 0u);
    std::iota(keys.begin(), keys.end(), 0u);
    const auto report = [&](const char* name, double ns, double bytes) {
        std::printf("%6zu  %-44s%9.0f%9.0f%10.0f\n", count, name, ns / cycle(), ns, bytes);
    };
    const double half = static_cast<double>(count) / 2;
    Turns turn{count};
    report("bytes are enough (memmove)", time_of([&] {
        const size_t at = turn();
        const Record gone = records[at];
        std::memmove(&records[at], &records[at + 1], (count - 1 - at) * sizeof(Record));
        std::memmove(&records[at + 1], &records[at], (count - 1 - at) * sizeof(Record));
        records[at] = gone;
        clobber();
    }), half * 64);
    report("each head changes, one by one", time_of([&] {
        const size_t at = turn();
        const Record gone = records[at];
        move_one_by_one<-1>(&records[at + 1], count - 1 - at);
        move_one_by_one<1>(&records[count - 2], count - 1 - at);
        records[at] = gone;
        clobber();
    }), half * 64);
#if defined(__x86_64__)
    report("each head changes, eight words at a time", time_of([&] {
        const size_t at = turn();
        const Record gone = records[at];
        move_in_vectors<-1>(&records[at + 1], count - 1 - at);
        move_in_vectors<1>(&records[count - 2], count - 1 - at);
        records[at] = gone;
        clobber();
    }), half * 64);
#endif
    // The last record fills the hole, and the new one comes behind it.
    const auto exchange = [&](bool with_keys) {
        const size_t at = turn();
        const uint32_t place = places[at], last = static_cast<uint32_t>(count - 1);
        std::memmove(&places[at], &places[at + 1], (last - at) * 4);
        if (with_keys) {
            std::memmove(&keys[at], &keys[at + 1], (last - at) * 4);
        }
        const Record gone = records[place];
        if (place != last) {
            for (uint32_t i = 0; i != last; ++i) {
                places[i] = places[i] == last ? place : places[i];
            }
            for (int i = 0; i != 3; ++i) {
                const uint64_t word = word_of(records[last].heads[i]);
                set_word(records[place].heads[i], word + ((uint64_t{last - place} * sizeof(Record)) & (0 - (word & 1))));
            }
            std::memcpy(static_cast<void*>(&records[place]), &records[last], offsetof(Record, heads));
        }
        std::memmove(&places[at + 1], &places[at], (last - at) * 4);
        places[at] = last;
        if (with_keys) {
            std::memmove(&keys[at + 1], &keys[at], (last - at) * 4);
            keys[at] = static_cast<uint32_t>(at);
        }
        records[last] = gone;
        clobber();
    };
    report("records stay, index of places", time_of([&] { exchange(false); }), half * 4 + 64);
    report("records stay, index of places and keys", time_of([&] { exchange(true); }), half * 8 + 64);
}

// The same with 20 records, in lists that no cache has: out of the middle and back, at a place that nobody can guess.
void run_cold() {
    constexpr size_t LISTS = 20'000, COUNT = 20;
    struct List {
        std::uint8_t places[24];
        Record records[COUNT + 1];
    };
    std::vector<List> lists(LISTS);
    for (List& list : lists) {
        for (size_t i = 0; i != COUNT; ++i) {
            list.places[i] = static_cast<std::uint8_t>(i);
            for (Head& head : list.records[i].heads) {
                set_word(head, 4096 + (i % 3 != 0));
            }
        }
    }
    std::vector<uint32_t> random(1 << 16);
    std::mt19937 generator(3);
    for (uint32_t& x : random) {
        x = generator();
    }
    size_t step = 0;
    const auto report = [&](const char* name, auto exchange) {
        const double ns = time_of([&] {
            const uint32_t x = random[step++ & 0xffff];
            exchange(lists[x % LISTS], (x >> 16) % (COUNT - 1));
            clobber();
        });
        std::printf("%6zu  %-44s%9.0f%9.0f\n", COUNT, name, ns / cycle(), ns);
    };
    std::printf("\nthe same in one of %zu lists, at a random place: cycles, ns\n", LISTS);
    report("bytes are enough (memmove)", [&](List& list, size_t at) {
        Record* const records = list.records;
        const Record gone = records[at];
        std::memmove(&records[at], &records[at + 1], (COUNT - 1 - at) * sizeof(Record));
        std::memmove(&records[at + 1], &records[at], (COUNT - 1 - at) * sizeof(Record));
        records[at] = gone;
    });
    report("each head changes, one by one", [&](List& list, size_t at) {
        Record* const records = list.records;
        const Record gone = records[at];
        move_one_by_one<-1>(&records[at + 1], COUNT - 1 - at);
        move_one_by_one<1>(&records[COUNT - 2], COUNT - 1 - at);
        records[at] = gone;
    });
#if defined(__x86_64__)
    report("each head changes, eight words at a time", [&](List& list, size_t at) {
        Record* const records = list.records;
        const Record gone = records[at];
        move_in_vectors<-1>(&records[at + 1], COUNT - 1 - at);
        move_in_vectors<1>(&records[COUNT - 2], COUNT - 1 - at);
        records[at] = gone;
    });
#endif
    report("records stay, index of places", [&](List& list, size_t at) {
        const std::uint8_t place = list.places[at];
        std::memmove(&list.places[at], &list.places[at + 1], COUNT - 1 - at);
        list.records[place].numbers[0] += 1;
        std::memmove(&list.places[at + 1], &list.places[at], COUNT - 1 - at);
        list.places[at] = place;
    });
}

}  // namespace

int main() {
    std::printf("take one of n records out and put it back: cycles, ns, bytes that changed place\n");
    for (const size_t count : {8, 20, 50, 100, 400, 2000}) {
        run(count);
    }
    run_cold();
}
