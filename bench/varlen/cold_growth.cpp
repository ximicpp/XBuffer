// MSVC x64 diagnosis for the 48 KiB hot field in skew.cpp.
// Keep working-set queries, step timings and the unmodified batch test separate.
#define XBUFFER_BENCH_SKEW_NO_MAIN
#include "skew.cpp"
#include <windows.h>
#include <psapi.h>

namespace {
constexpr U page = 4096, first = 16384 - 64, added = 5 * page;
constexpr U slack = first - page; // one previously committed page beyond used_end
enum class Setup { Cold, Committed, NewResident, AllResident };

U resident(char* payload) {
    PSAPI_WORKING_SET_EX_INFORMATION pages[6]{};
    const auto start = reinterpret_cast<std::uintptr_t>(payload) + slack;
    CHECK(start % page == 0);
    for (U i = 0; i < 6; ++i)
        pages[i].VirtualAddress = reinterpret_cast<void*>(start + i * page);
    CHECK(QueryWorkingSetEx(GetCurrentProcess(), pages, sizeof pages));
    U n = 0;
    for (auto& p : pages) n += p.VirtualAttributes.Valid != 0;
    return n;
}

// Intervene before the *same* append. Precommit via the normal raw API,
// then touch five newly committed pages or all six untouched pages.
Q jump(Setup setup, bool query, U& before, U& after) {
    trim_stable_cache();
    auto b = create();
    auto v = b.root().text();
    auto* const base = b.raw().data();
    const auto epoch = b.raw().epoch();
    for (U j = 0; j < 321; ++j) {
        const auto i = field(j, true);
        CHECK(v[i].append(chunks[i]));
    }
    const auto& s = b.plain_root().text[0];
    const auto addr = reinterpret_cast<std::uintptr_t>(s.data());
    CHECK(s.size() == 7936 && s.capacity() == 7936 && field(321, true) == 0);
    CHECK(b.get_size() == first && b.accessible_bytes() == first);
    if (setup != Setup::Cold) {
        CHECK(b.raw().grow(added) && b.get_size() == first + added);
        CHECK(b.accessible_bytes() == first + added);
        CHECK(b.raw().arena()->used_end <= slack);
        if (setup == Setup::NewResident || setup == Setup::AllResident) {
            const auto start = setup == Setup::NewResident ? first : slack;
            for (U i = start; i < first + added; i += page) static_cast<volatile char*>(base)[i] = 0;
        }
    }
    if (query) before += resident(base);
    const auto t = Clock::now();
    CHECK(v[0].append(chunks[0]));
    const auto dt = elapsed(t);
    if (query) after += resident(base);
    CHECK(b.raw().data() == base && b.raw().epoch() == epoch && b.get_size() == first + added);
    CHECK(b.accessible_bytes() == first + added && reinterpret_cast<std::uintptr_t>(s.data()) == addr);
    CHECK(s.size() == 7967 && s.capacity() == 31775 && s.c_str()[7967] == '\0');
    return dt;
}

void isolate(U n) {
    constexpr const char* names[] = {"cold", "committed", "new_resident", "all_resident"};
    std::vector<Q> times[4];
    U before[4]{}, after[4]{};
    for (auto& t : times) t.reserve(n);
    for (U i = 0; i < n; ++i) for (U k = 0; k < 4; ++k) {
        const auto j = (i + k) % 4;
        times[j].push_back(jump(Setup(j), false, before[j], after[j]));
    }
    for (U j = 0; j < 4; ++j) {
        constexpr U checks = 101;
        for (U i = 0; i < checks; ++i) jump(Setup(j), true, before[j], after[j]);
        auto& t = times[j];
        std::sort(t.begin(), t.end());
        std::printf("jump,%s,%u,%llu,%llu,%llu,%u,%u,%u\n",
                    names[j], n,
                    percentile(t, 50), percentile(t, 95), percentile(t, 99), checks, before[j], after[j]);
    }
}

// Observe deferred first touches too. Measure every append, including those
// which do not change capacity. Record the maximum per batch separately.
void tails(U n, bool cold) {
    std::vector<Q> all, peaks, growth, plain;
    peaks.reserve(n);
    growth.reserve(std::size_t(n) * 128);
    all.reserve(std::size_t(n) * steps);
    plain.reserve(std::size_t(n) * steps);
    trim_stable_cache();
    if (!cold) for (int i = 0; i < 3; ++i) sink = batch(true);
    for (U i = 0; i < n; ++i) {
        if (cold) trim_stable_cache();
        auto b = create();
        auto v = b.root().text();
        const auto& text = b.plain_root().text;
        Q peak = 0;
        for (U j = 0; j < steps; ++j) {
            const auto a = field(j, true);
            const bool grows = text[a].size() + 31 > text[a].capacity();
            const auto t = Clock::now();
            CHECK(v[a].append(chunks[a]));
            const auto dt = elapsed(t);
            all.push_back(dt);
            (grows ? growth : plain).push_back(dt);
            peak = (std::max)(peak, dt);
        }
        peaks.push_back(peak);
    }
    auto report = [&](const char* name, std::vector<Q>& v) {
        CHECK(!v.empty());
        std::sort(v.begin(), v.end());
        std::printf("tails,%s,%s,%zu,%llu,%llu,%llu,%llu,%llu\n", cold ? "cold" : "warm",
                    name, v.size(), percentile(v, 50), percentile(v, 95), percentile(v, 99),
                    v[(v.size() * 999 + 999) / 1000 - 1], v[(v.size() * 9999 + 9999) / 10000 - 1]);
    };
    report("all", all);
    report("plain", plain);
    report("growth", growth);
    report("peak", peaks);
}
} // namespace

int main(int argc, char** argv) {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    CHECK(info.dwPageSize == page && argc == 2);
    const int n = std::atoi(argv[1]);
    CHECK(n > 0 && n <= 10000);
    for (U i = 0; i < 9; ++i) chunks[i].assign(31, char('a' + i));
    isolate(U(n));
    tails(U(n), true);
    tails(U(n), false);
    return 0;
}
