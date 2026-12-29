// What every format provides to the driver, and what a cycle measures.
#pragma once
#include <chrono>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "slg/trace.hpp"
#if SLG_WITH_COMPRESSION
#include <zstd.h>
#endif

namespace slg {

struct Traffic { std::uint64_t messages = 0, bytes = 0; };

struct CycleStats {
    std::map<std::string, std::int64_t> ns;   // "A.req_encode" -> nanoseconds of all its messages
    std::map<std::string, Traffic> traffic;   // "A.request" -> what was sent
    std::uint64_t read_sum = 0;               // of what the clients read, the same for every format
    void count(const std::string& key, std::size_t bytes) { auto& t = traffic[key]; ++t.messages; t.bytes += bytes; }
};

// Written as in the program of 2.x that server.py compares with: a compiler lays out what lies between the two readings of
// the clock by what is around them, and that alone changed messages of 40 ns by 15%.
template <class F> void timed(CycleStats& st, const char* key, F&& f) {
    const auto start = std::chrono::steady_clock::now();
    f();
    st.ns[key] += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
}
template <class F> void timed(CycleStats& st, const std::string& key, F&& f) { timed(st, key.c_str(), f); }

// The storage process checks the player that it receives and keeps the bytes. A format whose check needs no objects of the
// game (the Verifier of FlatBuffers, the parser of Protocol Buffers) runs only that. The others decode, which is their check.
template <class Codec, class T> void store_check(Codec& codec, std::span<const std::uint8_t> in, T& scratch) {
    if constexpr (requires { codec.store_check(in, scratch); }) codec.store_check(in, scratch);
    else codec.decode(in, scratch);
}

// The same hint for every format: when the result of a battle arrives, the scene server starts to load the armies that it
// is about to write.
template <class In, class A> void prefetch_army_for_apply(In& in, const A& a) {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(&a, 1);
    if (const auto& heroes = in[a.heroes]; !heroes.empty()) __builtin_prefetch(&heroes[0], 1);
    if (const auto& troops = in[a.troops]; !troops.empty()) __builtin_prefetch(&troops[0], 1);
    if (const auto& buffs = in[a.buffs]; !buffs.empty()) __builtin_prefetch(&buffs[0], 1);
#else
    (void)in, (void)a;
#endif
}

// Size after zstd at level 3, one frame per message. Only for the sizes, never timed.
#if SLG_WITH_COMPRESSION
inline constexpr bool compression = true;
inline std::size_t zstd_size(std::string_view bytes) {
    static thread_local ZSTD_CCtx* context = ZSTD_createCCtx();
    static thread_local std::string out;
    out.resize(ZSTD_compressBound(bytes.size()));
    return ZSTD_compressCCtx(context, out.data(), out.size(), bytes.data(), bytes.size(), 3);
}
#else
inline constexpr bool compression = false;
inline std::size_t zstd_size(std::string_view) { return 0; }
#endif

// What was sent, kept to be compressed after the timed work of a round: the tables of zstd would push the data of the
// server out of its cache.
struct WireLog {
    std::string bytes;
    std::vector<std::size_t> ends;
    void clear() { bytes.clear(); ends.clear(); }
    void add(std::string_view message) { bytes.append(message); ends.push_back(bytes.size()); }
    std::size_t size() const { return ends.size(); }
    std::string_view at(std::size_t i) const {
        const std::size_t begin = i ? ends[i - 1] : 0;
        return std::string_view(bytes).substr(begin, ends[i] - begin);
    }
};
inline void count_all(CycleStats& st, const std::string& key, const WireLog& log) {
    for (std::size_t i = 0; i < log.size(); ++i) {
        st.count(key, log.at(i).size());
        if (compression) st.count(key + "_zstd", zstd_size(log.at(i)));
    }
}

inline std::string_view text(std::span<const std::uint8_t> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
inline std::span<const std::uint8_t> octets(std::string_view bytes) {
    return {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

// One format. Encoders, decoders, buffers and decoded objects live as long as it does and are reused for every message.
struct Runner {
    virtual ~Runner() = default;
    virtual std::string name() const = 0;
    virtual void setup(const Scale& sc, std::uint64_t seed) = 0;
    virtual void run_cycle(int cycle, CycleStats& st) = 0;
    virtual std::uint64_t world_digest() = 0;
};

// The buffers of an encoder that keeps one per kind of message.
enum Slot : int { kReq, kRes, kOut, kBack, kView, kDelta, kSlots };

} // namespace slg
