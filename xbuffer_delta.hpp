#pragma once
// Delta sync: send only what changed to a receiver that holds a copy
// (docs/DELTA_SYNC.md). The sender keeps one XDeltaBaseline per receiver;
// save_delta_into<T> writes, per changed 64-byte block, a byte mask and the
// changed bytes, and advances the baseline. apply_delta_verified<T> patches
// the receiver, verifies the result as load_verified<T> does, and rolls back
// on rejection. A baseline's first delta is a key delta against zeros.
// Included at the end of xbuffer.hpp.

#include <algorithm>
#include <tuple>
#include <cstddef>
#include <atomic>
#include <bit>
#include <ctime>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <vector>
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <emmintrin.h>
#endif
// Byte gather and scatter of the change blocks: SSSE3 (checked at run time)
// on x86-64, NEON on AArch64, plain code elsewhere.
#if defined(__x86_64__) || defined(_M_X64) || defined(_M_AMD64)
#include <tmmintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#define XBUFFER_DELTA_SHUFFLE_X86 1
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define XBUFFER_DELTA_SHUFFLE_NEON 1
#endif


// Prefetch for write: a delta touches a few lines scattered over a large
// buffer; fetching them at once overlaps the misses.

namespace xbuffer {

    namespace detail {
        // Delta sync, shared deltas and the publisher read and write
        // little-endian bytes. A big-endian host (XBUFFER_PORTABLE) converts
        // between its host-order images and records and those bytes through
        // portable_codec<T>, which contrib/portable/xbuffer_portable.hpp
        // defines (contrib/portable/README.md): to_wire and to_host of a whole
        // image, reverse_slice of a record's bytes. That header comes before
        // any XBuffer header there (it sets XBUFFER_DETAIL_PORTABLE_CODEC,
        // then includes the library); without it each template entry refuses
        // to compile. A little-endian host never names it.
        template <class T> struct portable_codec;
        template <class...> inline constexpr bool delta_host_refused = false;
    } // namespace detail

#if XBUFFER_DETAIL_BIG_ENDIAN && !defined(XBUFFER_DETAIL_PORTABLE_CODEC)
#  define XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(...)                                                        \
    static_assert(::xbuffer::detail::delta_host_refused<__VA_ARGS__>,                                \
                  "XBuffer: on a big-endian host, delta sync, shared deltas and the publisher need "  \
                  "contrib/portable/xbuffer_portable.hpp, included before any XBuffer header "        \
                  "(contrib/portable/README.md)")
#else
#  define XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(...) static_assert(true)
#endif

// Test builds only, set for a whole executable (on the CMake target):
// XBUFFER_TEST_DELTA_WIRE_PATH gives a little-endian receiver the big-endian
// receive path too, taken while DeltaAccess::test_wire_path() is set
// (contrib/portable first; a differential fuzz compares the two paths).
#if XBUFFER_DETAIL_BIG_ENDIAN || defined(XBUFFER_TEST_DELTA_WIRE_PATH)
#  define XBUFFER_DETAIL_DELTA_WIRE_PATH 1
#else
#  define XBUFFER_DETAIL_DELTA_WIRE_PATH 0
#endif

    // Delta format 2.0 (docs/DELTA_SYNC.md), little-endian. A delta writes image bytes [32, used_end): the
    // header's free_dir and free_bytes, then the payload; [0, 32) never changes. Two frames:
    // - Block frame (key deltas, deltas found by comparing): 'X' 'D', format byte (major << 4 | minor),
    //   flags byte, stream (u64), then varints: version, with EXTENT (used_end - 40) / 8, block count.
    //   Block k is image bytes [64k, 64k + 64) (block 0 only from 32 on).
    // - Run frame (RUNS: from an XDeltaRecord::touches baseline's touch marks): 'X' 'D', format, flags,
    //   stream (u64), version (u32), with EXTENT a varint (used_end - 40) / 8, with DIGEST the digest,
    //   then runs to the end: varint gap (from the previous run's end; the first from 32), varint
    //   nonzero length, the bytes.
    inline constexpr std::uint32_t XDELTA_FORMAT_MAJOR = 2;
    inline constexpr std::uint32_t XDELTA_FORMAT_MINOR = 0;
    inline constexpr std::uint32_t XDELTA_FLAG_KEY = 1u;    // apply to an all-zero image; carries the fingerprint
    inline constexpr std::uint32_t XDELTA_FLAG_RUNS = 2u;   // a run frame (never with KEY)
    inline constexpr std::uint32_t XDELTA_FLAG_DIGEST = 4u; // carries the digest of the resulting image [32, used_end)
    inline constexpr std::uint32_t XDELTA_FLAG_EXTENT = 8u; // carries used_end (else unchanged)
    inline constexpr std::uint32_t XDELTA_FLAGS_KNOWN = 15u;
    inline constexpr std::size_t XDELTA_HEADER_FIXED = 12;  // block frame: bytes before the varints
    inline constexpr std::size_t XDELTA_RUN_HEADER = 16;    // run frame: bytes before the optional fields
    inline constexpr std::size_t XDELTA_IMAGE_BEGIN = 32;   // the first image byte a delta writes

    /// What the receiver checked for the last delta it applied
    /// (XDeltaCursor::last_check()).
    enum class XDeltaCheck : std::uint8_t {
        key,       ///< a key delta: the whole payload was verified
        none,      ///< no longer reported (2.5 and before)
        in_place,  ///< no longer reported (2.5 and before)
        full,      ///< the whole payload was verified after the delta was applied
        admit,     ///< trust tier admit (XReceiver on a trusted link, xbuffer_receiver.hpp): the delta's
                   ///< framing and bounds and the root's place only; the payload was not verified
    };

    namespace detail {
        inline constexpr std::size_t delta_block = 64;  // block size of the block section

        // A baseline's copy of the payload: 64-byte aligned (a block per
        // cache line), zero-filled as it grows, with room (a key delta
        // reserves a quarter more; growth past it doubles), moved with
        // memcpy.
        class DeltaCopy {
        public:
            DeltaCopy() noexcept = default;
            DeltaCopy(const DeltaCopy& other) { *this = other; }
            DeltaCopy(DeltaCopy&& other) noexcept { swap(other); }
            DeltaCopy& operator=(const DeltaCopy& other) {
                if (this == &other) return *this;
                if (other.size_ > cap_) reallocate(other.size_, 0);
                if (other.size_ != 0) std::memcpy(data_, other.data_, other.size_);
                size_ = other.size_;
                return *this;
            }
            DeltaCopy& operator=(DeltaCopy&& other) noexcept {
                DeltaCopy(std::move(other)).swap(*this);
                return *this;
            }
            ~DeltaCopy() { release(); }
            void swap(DeltaCopy& other) noexcept {
                std::swap(data_, other.data_);
                std::swap(size_, other.size_);
                std::swap(cap_, other.cap_);
            }
            char* data() noexcept { return data_; }
            const char* data() const noexcept { return data_; }
            std::size_t size() const noexcept { return size_; }
            bool empty() const noexcept { return size_ == 0; }
            void clear() noexcept { size_ = 0; }
            // n zero bytes (the old ones are not kept).
            void assign_zero(std::size_t n) {
                if (n > cap_) reallocate(n + n / 4, 0);
                if (n != 0) std::memset(data_, 0, n);
                size_ = n;
            }
            // Grows with zeros, or shrinks (never allocating).
            void resize(std::size_t n) {
                if (n > cap_) reallocate(std::max(n, 2 * cap_), size_);
                if (n > size_) std::memset(data_ + size_, 0, n - size_);
                size_ = n;
            }
            void release() noexcept {
                if (data_) ::operator delete(data_, std::align_val_t{delta_block});
                data_ = nullptr;
                size_ = cap_ = 0;
            }

        private:
            void reallocate(std::size_t cap, std::size_t keep) {
                cap = (cap + delta_block - 1) / delta_block * delta_block;
                char* fresh = static_cast<char*>(::operator new(cap, std::align_val_t{delta_block}));
                if (keep != 0) std::memcpy(fresh, data_, keep);
                if (data_) ::operator delete(data_, std::align_val_t{delta_block});
                data_ = fresh;
                cap_ = cap;
            }
            char* data_ = nullptr;
            std::size_t size_ = 0, cap_ = 0;
        };

        // A delta header, decoded.
        struct DeltaHeader {
            std::uint32_t flags = 0;        // XDELTA_FLAG_*
            std::uint64_t stream = 0;       // the sender's baseline stream (nonzero)
            std::uint32_t version = 0;      // version after this delta (>= 1); a non-key delta applies to version - 1
            std::uint32_t used_bytes = 0;   // used_end after this delta
            std::uint32_t block_count = 0;  // entries of the block section (run frame: runs)
        };

        // A block the sender found: its payload offset, whether it is sent
        // whole, and the mask of its changed bytes (bit k: byte offset + k).
        struct DeltaBlock {
            std::uint32_t offset;
            std::uint32_t whole;
            std::uint64_t mask;
        };
        // A received block: payload offset, where its bytes start in the
        // delta, its byte mask. (Run frame: the blocks its runs write, src
        // unused.)
        struct DeltaBlockRef {
            std::uint32_t offset;
            std::uint32_t src;
            std::uint64_t mask;
        };
        // A run of a received run frame: image offset, bytes, where they
        // start in the delta.
        struct DeltaRunRef {
            std::uint32_t offset;
            std::uint32_t bytes;
            std::uint32_t src;
        };

        // ---- xxHash64 (the digest of XDELTA_FLAG_DIGEST, seed 0) -------------
        inline constexpr std::uint64_t xxh_p1 = 0x9E3779B185EBCA87ull;
        inline constexpr std::uint64_t xxh_p2 = 0xC2B2AE3D27D4EB4Full;
        inline constexpr std::uint64_t xxh_p3 = 0x165667B19E3779F9ull;
        inline constexpr std::uint64_t xxh_p4 = 0x85EBCA77C2B2AE63ull;
        inline constexpr std::uint64_t xxh_p5 = 0x27D4EB2F165667C5ull;

        inline std::uint64_t xxh_read64(const unsigned char* p) noexcept {
            std::uint64_t v;
            std::memcpy(&v, p, 8);
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) v = byteswap64(v);  // xxHash reads little-endian words
            return v;
        }
        inline std::uint32_t xxh_read32(const unsigned char* p) noexcept {
            std::uint32_t v;
            std::memcpy(&v, p, 4);
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) v = byteswap32(v);
            return v;
        }
        inline std::uint64_t xxh_round(std::uint64_t acc, std::uint64_t input) noexcept {
            acc += input * xxh_p2;
            acc = std::rotl(acc, 31);
            return acc * xxh_p1;
        }
        inline std::uint64_t xxh_merge(std::uint64_t acc, std::uint64_t value) noexcept {
            acc ^= xxh_round(0, value);
            return acc * xxh_p1 + xxh_p4;
        }

        inline std::uint64_t xxh64(const void* data, std::size_t length, std::uint64_t seed = 0) noexcept {
            const auto* p = static_cast<const unsigned char*>(data);
            const auto* const end = p + length;
            std::uint64_t h;
            if (length >= 32) {
                std::uint64_t v1 = seed + xxh_p1 + xxh_p2;
                std::uint64_t v2 = seed + xxh_p2;
                std::uint64_t v3 = seed;
                std::uint64_t v4 = seed - xxh_p1;
                const auto* const limit = end - 32;
                do {
                    v1 = xxh_round(v1, xxh_read64(p));
                    v2 = xxh_round(v2, xxh_read64(p + 8));
                    v3 = xxh_round(v3, xxh_read64(p + 16));
                    v4 = xxh_round(v4, xxh_read64(p + 24));
                    p += 32;
                } while (p <= limit);
                h = std::rotl(v1, 1) + std::rotl(v2, 7) + std::rotl(v3, 12) + std::rotl(v4, 18);
                h = xxh_merge(h, v1);
                h = xxh_merge(h, v2);
                h = xxh_merge(h, v3);
                h = xxh_merge(h, v4);
            } else {
                h = seed + xxh_p5;
            }
            h += static_cast<std::uint64_t>(length);
            while (end - p >= 8) {
                h ^= xxh_round(0, xxh_read64(p));
                h = std::rotl(h, 27) * xxh_p1 + xxh_p4;
                p += 8;
            }
            if (end - p >= 4) {
                h ^= static_cast<std::uint64_t>(xxh_read32(p)) * xxh_p1;
                h = std::rotl(h, 23) * xxh_p2 + xxh_p3;
                p += 4;
            }
            while (p < end) {
                h ^= static_cast<std::uint64_t>(*p) * xxh_p5;
                h = std::rotl(h, 11) * xxh_p1;
                ++p;
            }
            h ^= h >> 33;
            h *= xxh_p2;
            h ^= h >> 29;
            h *= xxh_p3;
            h ^= h >> 32;
            return h;
        }

        // ---- LEB128 (unsigned, at most 5 bytes, values below 2^32) -------
        inline std::size_t delta_varint_size(std::uint32_t v) noexcept {
            return v < (1u << 7) ? 1u : v < (1u << 14) ? 2u : v < (1u << 21) ? 3u : v < (1u << 28) ? 4u : 5u;
        }
        inline char* delta_put_varint(char* p, std::uint32_t v) noexcept {
            if (v < 0x80u) [[likely]] {
                *p = static_cast<char>(v);
                return p + 1;
            }
            while (v >= 0x80u) {
                *p++ = static_cast<char>((v & 0x7Fu) | 0x80u);
                v >>= 7;
            }
            *p++ = static_cast<char>(v);
            return p;
        }
        // False on truncation, a value of 2^32 or more, or more than 5 bytes.
        XBUFFER_DETAIL_NOINLINE inline bool delta_get_varint_long(const unsigned char*& p, const unsigned char* end,
                                                                  std::uint32_t& out) noexcept {
            std::uint32_t v = 0;
            for (unsigned shift = 0; shift < 35; shift += 7) {
                if (p == end) return false;
                const unsigned b = *p++;
                if (shift == 28 && b > 0x0Fu) return false;
                v |= static_cast<std::uint32_t>(b & 0x7Fu) << shift;
                if ((b & 0x80u) == 0) {
                    out = v;
                    return true;
                }
            }
            return false;
        }
        // delta_get_varint_long, a value of one byte inline.
        XBUFFER_DETAIL_INLINE bool delta_get_varint(const unsigned char*& p, const unsigned char* end,
                                                    std::uint32_t& out) noexcept {
            if (p != end && *p < 0x80u) [[likely]] {
                out = *p++;
                return true;
            }
            return delta_get_varint_long(p, end, out);
        }

        // delta_get_varint with values of one and two bytes inline.
        XBUFFER_DETAIL_INLINE bool delta_get_varint_short(const unsigned char*& p, const unsigned char* end,
                                                         std::uint32_t& out) noexcept {
            if (end - p >= 2 && (p[0] < 0x80u || p[1] < 0x80u)) [[likely]] {
                const bool one = p[0] < 0x80u;
                out = one ? p[0] : (p[0] & 0x7Fu) | (std::uint32_t(p[1]) << 7);
                p += one ? 1 : 2;
                return true;
            }
            return delta_get_varint(p, end, out);
        }

        // ---- byte comparison ------------------------------------------------
        // Byte k of the word in memory is byte k of the value (bits 8k to
        // 8k + 7) on every host.
        inline std::uint64_t delta_load64(const char* p) noexcept {
            std::uint64_t v;
            std::memcpy(&v, p, 8);
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) v = byteswap64(v);
            return v;
        }

        // Format fields are little-endian. A big-endian host reads and writes
        // them through these (the little-endian branches at the call sites
        // copy them as they are; on a little-endian host only the test
        // receive path of XBUFFER_TEST_DELTA_WIRE_PATH calls these).
        template <class U>
        inline U delta_le(U v) noexcept {
            if constexpr (!XBUFFER_DETAIL_BIG_ENDIAN) return v;
            else if constexpr (sizeof(U) == 8) return static_cast<U>(byteswap64(static_cast<std::uint64_t>(v)));
            else return static_cast<U>(byteswap32(static_cast<std::uint32_t>(v)));
        }
        template <class U>
        inline void delta_store_le(void* p, U v) noexcept {
            v = delta_le(v);
            std::memcpy(p, &v, sizeof v);
        }
        template <class U>
        inline U delta_load_le(const void* p) noexcept {
            U v;
            std::memcpy(&v, p, sizeof v);
            return delta_le(v);
        }

        // Bit k is set when byte k of x (in memory order) is nonzero.
        inline std::uint64_t delta_byte_flags(std::uint64_t x) noexcept {
            constexpr std::uint64_t lows = 0x7F7F7F7F7F7F7F7Full;
            const std::uint64_t high = (((x & lows) + lows) | x) & ~lows;  // 0x80 in each nonzero byte
            return ((high >> 7) * 0x0102040810204080ull) >> 56;
        }

        // Bit k is set when a[k] != b[k], k in [0, 64). Portable version.
        inline std::uint64_t delta_block_mask_words(const char* a, const char* b) noexcept {
            std::uint64_t x[8];
            std::uint64_t any = 0;
            for (std::size_t k = 0; k < 8; ++k) {
                x[k] = delta_load64(a + 8 * k) ^ delta_load64(b + 8 * k);
                any |= x[k];
            }
            if (any == 0) return 0;
            std::uint64_t m = 0;
            for (std::size_t k = 0; k < 8; ++k) m |= delta_byte_flags(x[k]) << (8 * k);
            return m;
        }

        // Bit k is set when a[k] != b[k], k in [0, 64).
        inline std::uint64_t delta_block_mask(const char* a, const char* b) noexcept {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
            const auto load = [](const char* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); };
            const __m128i e0 = _mm_cmpeq_epi8(load(a), load(b));
            const __m128i e1 = _mm_cmpeq_epi8(load(a + 16), load(b + 16));
            const __m128i e2 = _mm_cmpeq_epi8(load(a + 32), load(b + 32));
            const __m128i e3 = _mm_cmpeq_epi8(load(a + 48), load(b + 48));
            if (_mm_movemask_epi8(_mm_and_si128(_mm_and_si128(e0, e1), _mm_and_si128(e2, e3))) == 0xFFFF) return 0;
            const std::uint64_t equal = std::uint64_t(std::uint32_t(_mm_movemask_epi8(e0))) |
                                        (std::uint64_t(std::uint32_t(_mm_movemask_epi8(e1))) << 16) |
                                        (std::uint64_t(std::uint32_t(_mm_movemask_epi8(e2))) << 32) |
                                        (std::uint64_t(std::uint32_t(_mm_movemask_epi8(e3))) << 48);
            return ~equal;
#elif defined(XBUFFER_DELTA_SHUFFLE_NEON)
            // Four 16-byte loads of each side: exactly the block's 64 bytes.
            const auto load = [](const char* p) { return vld1q_u8(reinterpret_cast<const std::uint8_t*>(p)); };
            const uint8x16_t e0 = vceqq_u8(load(a), load(b));
            const uint8x16_t e1 = vceqq_u8(load(a + 16), load(b + 16));
            const uint8x16_t e2 = vceqq_u8(load(a + 32), load(b + 32));
            const uint8x16_t e3 = vceqq_u8(load(a + 48), load(b + 48));
            if (vminvq_u8(vandq_u8(vandq_u8(e0, e1), vandq_u8(e2, e3))) == 0xFF) return 0;
            // Each equal byte keeps its bit weight within its group of eight;
            // three pairwise additions sum each group into a byte, giving the
            // 64-bit equality mask.
            alignas(16) static constexpr std::uint8_t weights[16] = {1, 2, 4, 8, 16, 32, 64, 128,
                                                                     1, 2, 4, 8, 16, 32, 64, 128};
            const uint8x16_t w = vld1q_u8(weights);
            const uint8x16_t pairs01 = vpaddq_u8(vandq_u8(e0, w), vandq_u8(e1, w));
            const uint8x16_t pairs23 = vpaddq_u8(vandq_u8(e2, w), vandq_u8(e3, w));
            const uint8x16_t quads = vpaddq_u8(pairs01, pairs23);
            const uint8x16_t octets = vpaddq_u8(quads, quads);
            return ~vgetq_lane_u64(vreinterpretq_u64_u8(octets), 0);
#else
            return delta_block_mask_words(a, b);
#endif
        }

        // Encoded size of a block section and the payload bytes it carries.
        struct DeltaBlockTotals {
            std::size_t encoded = 0;
            std::uint64_t changed = 0;
            std::uint64_t compared = 0;  // payload bytes compared
        };

        // The blocks a sender found: a growable array written through a
        // pointer. Copies start empty (it is scratch).
        class DeltaBlockBuffer {
        public:
            DeltaBlockBuffer() = default;
            DeltaBlockBuffer(const DeltaBlockBuffer&) noexcept {}
            DeltaBlockBuffer& operator=(const DeltaBlockBuffer&) noexcept {
                size_ = 0;
                return *this;
            }
            DeltaBlockBuffer(DeltaBlockBuffer&&) noexcept = default;
            DeltaBlockBuffer& operator=(DeltaBlockBuffer&&) noexcept = default;

            const DeltaBlock* begin() const noexcept { return data_.get(); }
            const DeltaBlock* end() const noexcept { return data_.get() + size_; }
            std::size_t size() const noexcept { return size_; }
            bool empty() const noexcept { return size_ == 0; }
            const DeltaBlock& operator[](std::size_t k) const noexcept { return data_[k]; }
            void release() noexcept {
                data_.reset();
                size_ = cap_ = 0;
            }
            // Room for n blocks from the start; returns the start.
            DeltaBlock* reset_for(std::size_t n) {
                size_ = 0;
                if (cap_ < n) {
                    const std::size_t cap = std::max<std::size_t>(n, std::max<std::size_t>(16, cap_ * 2));
                    data_.reset(new DeltaBlock[cap]);
                    cap_ = cap;
                }
                return data_.get();
            }
            void commit(const DeltaBlock* end) noexcept { size_ = std::size_t(end - data_.get()); }

        private:
            std::unique_ptr<DeltaBlock[]> data_;
            std::size_t size_ = 0, cap_ = 0;
        };

        // Bits set in x: one multiply (without a popcount instruction,
        // baseline x86-64, std::popcount is a library call or a long
        // sequence).
        inline unsigned delta_popcount(std::uint64_t x) noexcept {
#if defined(__POPCNT__) || defined(__aarch64__) || defined(_M_ARM64)
            return static_cast<unsigned>(std::popcount(x));
#else
            x = x - ((x >> 1) & 0x5555555555555555ull);
            x = (x & 0x3333333333333333ull) + ((x >> 2) & 0x3333333333333333ull);
            x = (x + (x >> 4)) & 0x0F0F0F0F0F0F0F0Full;
            return static_cast<unsigned>((x * 0x0101010101010101ull) >> 56);
#endif
        }
        // A block goes whole (no mask) when mask bytes plus changed bytes
        // reach 64. Its size after the skip varint: selector, nonzero mask
        // bytes, changed bytes (or 64).
        struct DeltaBlockForm {
            bool whole;
            std::size_t size;     // encoded, after the skip varint
            std::size_t changed;  // bytes carried
        };
        // inside: all 64 bytes of the block lie in the range sent.
        inline DeltaBlockForm delta_block_form(std::uint64_t mask, bool inside) noexcept {
            const std::size_t changed = delta_popcount(mask);
            const std::size_t masked = delta_popcount(delta_byte_flags(mask)) + changed;
            if (inside && masked >= delta_block) return {true, 1u + delta_block, delta_block};
            return {false, 1u + masked, changed};
        }
        // Appends block `index` with mask bytes `mask` (of [from, n)),
        // adding its encoded size (skip from `next`) to totals.
        inline void delta_append_block(DeltaBlock*& w, DeltaBlockTotals& totals, std::size_t& next, std::size_t index,
                                       std::uint64_t mask, std::size_t from, std::size_t n, bool whole_blocks) noexcept {
            const std::size_t start = index * delta_block;
            const bool inside = start >= from && start + delta_block <= n;
            const DeltaBlockForm form = whole_blocks && inside ? DeltaBlockForm{true, 1u + delta_block, delta_block}
                                                               : delta_block_form(mask, inside);
            totals.encoded += delta_varint_size(static_cast<std::uint32_t>(index - next)) + form.size;
            totals.changed += form.changed;
            *w++ = {static_cast<std::uint32_t>(start), form.whole ? 1u : 0u, mask};
            next = index + 1;
        }

        // The blocks (block k: payload bytes [64k, 64k + 64)) holding bytes
        // of [from, n) where cur differs from base (Update) or from zero
        // (!Update), with their masks, among the runs next_run picks
        // (next_run(k): the next [first, last) with first >= k, or first
        // past the blocks when none is left). With Update each differing
        // block is copied into base on the way. whole_blocks: a differing
        // block inside [from, n) goes whole.
        template <bool Update, typename NextRun>
        DeltaBlockTotals delta_scan(const char* cur, char* base, std::size_t from, std::size_t n,
                                    DeltaBlockBuffer& blocks, NextRun&& next_run, bool whole_blocks = false) {
            alignas(64) static constexpr char zeros[64] = {};
            DeltaBlockTotals totals;
            const std::size_t count = (n + delta_block - 1) / delta_block;
            const std::size_t full = n / delta_block;  // blocks that end by n (all but a shorter last)
            const std::size_t first = from / delta_block;  // the block from falls in
            const std::uint64_t first_mask = ~std::uint64_t(0) << (from % delta_block);
            DeltaBlock* w = blocks.reset_for(count - std::min(first, count));
            std::size_t next = 0;  // index of the block after the last one recorded
            const auto record = [&](std::size_t index, std::uint64_t mask) {
                delta_append_block(w, totals, next, index, mask, from, n, whole_blocks);
            };
            for (std::pair<std::size_t, std::size_t> run = next_run(first); run.first < count;
                 run = next_run(std::min(run.second, count))) {
                std::size_t index = std::max(run.first, first);
                const std::size_t last = std::min(run.second, full);
                if (index < last) totals.compared += (last - index) * delta_block;
                if (index == first && index < last) {
                    // The block from falls in: its bytes below from are not compared.
                    totals.compared -= from % delta_block;
                    const std::size_t i = index * delta_block;
                    const std::uint64_t m = delta_block_mask(cur + i, Update ? base + i : zeros) & first_mask;
                    if (m != 0) {
                        if constexpr (Update) std::memcpy(base + from, cur + from, i + delta_block - from);
                        record(index, m);
                    }
                    ++index;
                }
                for (; index < last; ++index) {
                    const std::size_t i = index * delta_block;
                    const std::uint64_t m = delta_block_mask(cur + i, Update ? base + i : zeros);
                    if (m == 0) [[likely]] continue;
                    if constexpr (Update) std::memcpy(base + i, cur + i, delta_block);
                    record(index, m);
                }
                if (full == count || run.second <= full) continue;
                // The last, shorter block.
                const std::size_t lo = full == first ? from : full * delta_block;
                const std::size_t i = full * delta_block;
                totals.compared += n - lo;
                std::uint64_t m = 0;
                std::size_t k = lo - i;
                for (; k % 8 != 0 && i + k < n; ++k) {
                    if (cur[i + k] != (Update ? base[i + k] : char(0))) {
                        m |= std::uint64_t(1) << k;
                        if constexpr (Update) base[i + k] = cur[i + k];
                    }
                }
                for (; n - (i + k) >= 8; k += 8) {
                    const std::uint64_t x = Update ? delta_load64(cur + i + k) ^ delta_load64(base + i + k)
                                                   : delta_load64(cur + i + k);
                    if (x == 0) continue;
                    m |= delta_byte_flags(x) << k;
                    if constexpr (Update) std::memcpy(base + i + k, cur + i + k, 8);
                }
                for (; i + k < n; ++k) {
                    if (cur[i + k] != (Update ? base[i + k] : char(0))) {
                        m |= std::uint64_t(1) << k;
                        if constexpr (Update) base[i + k] = cur[i + k];
                    }
                }
                if (m != 0) record(full, m);
            }
            blocks.commit(w);
            return totals;
        }
        struct DeltaEveryBlock {
            constexpr std::pair<std::size_t, std::size_t> operator()(std::size_t index) const noexcept {
                return {index, SIZE_MAX};
            }
        };

        inline DeltaBlockTotals delta_diff_update(const char* cur, char* base, std::size_t from, std::size_t n,
                                                  DeltaBlockBuffer& blocks, bool whole_blocks = false) {
            return delta_scan<true>(cur, base, from, n, blocks, DeltaEveryBlock{}, whole_blocks);
        }

        // The blocks of [from, n) where p is nonzero (those of a key delta of p).
        inline DeltaBlockTotals delta_nonzero_blocks(const char* p, std::size_t from, std::size_t n,
                                                     DeltaBlockBuffer& blocks, bool whole_blocks = false) {
            return delta_scan<false>(p, nullptr, from, n, blocks, DeltaEveryBlock{}, whole_blocks);
        }

        // Byte shuffles per mask byte m (bit j: byte j of a word): `gather`
        // byte i is the position of the i-th set bit (0x80 past popcount(m),
        // read as zero); `scatter` byte j is bit j's rank among the set
        // bits, else 8 + j (the old byte, from the upper half).
        struct DeltaShuffleTables {
            std::uint64_t gather[256];
            std::uint64_t scatter[256];
            unsigned char count[256];
        };
        constexpr DeltaShuffleTables make_delta_shuffle_tables() noexcept {
            DeltaShuffleTables t{};
            for (unsigned m = 0; m < 256; ++m) {
                std::uint64_t g = 0, sc = 0;
                unsigned k = 0;
                for (unsigned j = 0; j < 8; ++j) {
                    if ((m >> j) & 1u) {
                        g |= std::uint64_t(j) << (8 * k);
                        sc |= std::uint64_t(k) << (8 * j);
                        ++k;
                    } else {
                        sc |= std::uint64_t(8 + j) << (8 * j);
                    }
                }
                for (unsigned i = k; i < 8; ++i) g |= std::uint64_t(0x80) << (8 * i);
                t.gather[m] = g;
                t.scatter[m] = sc;
                t.count[m] = static_cast<unsigned char>(k);
            }
            return t;
        }
        inline constexpr DeltaShuffleTables delta_shuffle = make_delta_shuffle_tables();
        // Per bit mask m of a block's 8 words: the mask of their bytes.
        struct DeltaWordBytes {
            std::uint64_t of[256];
        };
        constexpr DeltaWordBytes make_delta_word_bytes() noexcept {
            DeltaWordBytes t{};
            for (unsigned m = 0; m < 256; ++m)
                for (unsigned j = 0; j < 8; ++j)
                    if ((m >> j) & 1u) t.of[m] |= std::uint64_t(0xFF) << (8 * j);
            return t;
        }
        inline constexpr DeltaWordBytes delta_word_bytes = make_delta_word_bytes();

        // Plain versions: a whole word is one copy, other words byte by byte.
        inline char* delta_put_masked_plain(char* p, const char* blk, std::uint64_t mask) noexcept {
            for (std::uint64_t sel = delta_byte_flags(mask); sel != 0; sel &= sel - 1) {
                const unsigned w = static_cast<unsigned>(std::countr_zero(sel));
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                const char* word = blk + 8 * w;
                if (bits == 0xFFu) {
                    std::memcpy(p, word, 8);
                    p += 8;
                } else {
                    for (unsigned b = bits; b != 0; b &= b - 1) *p++ = word[std::countr_zero(b)];
                }
            }
            return p;
        }
        inline const char* delta_get_masked_plain(char* blk, const char* src, std::uint64_t mask) noexcept {
            for (std::uint64_t sel = delta_byte_flags(mask); sel != 0; sel &= sel - 1) {
                const unsigned w = static_cast<unsigned>(std::countr_zero(sel));
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                char* word = blk + 8 * w;
                if (bits == 0xFFu) {
                    std::memcpy(word, src, 8);
                    src += 8;
                } else {
                    for (unsigned b = bits; b != 0; b &= b - 1) word[std::countr_zero(b)] = *src++;
                }
            }
            return src;
        }

        // Shuffle versions, one shuffle per word with a changed byte: the
        // gather stores 8 bytes per word (the output has 8 bytes of room past
        // its end), the scatter loads 8 (src has 8 readable bytes past the
        // block's).
#if defined(XBUFFER_DELTA_SHUFFLE_X86)
#if defined(_MSC_VER) && !defined(__clang__)
#define XBUFFER_DELTA_SSSE3
#else
#define XBUFFER_DELTA_SSSE3 __attribute__((target("ssse3")))
#endif
        inline bool delta_shuffle_supported() noexcept {
#if defined(__SSSE3__)
            return true;
#else
            static const bool supported = [] {
#if defined(_MSC_VER) && !defined(__clang__)
                int r[4] = {};
                __cpuid(r, 1);
                return (r[2] & (1 << 9)) != 0;
#else
                unsigned a = 0, b = 0, c = 0, d = 0;
                return __get_cpuid(1, &a, &b, &c, &d) != 0 && (c & (1u << 9)) != 0;
#endif
            }();
            return supported;
#endif
        }
        XBUFFER_DELTA_SSSE3 inline char* delta_put_masked_shuffle(char* p, const char* blk, std::uint64_t mask) noexcept {
            for (std::uint64_t sel = delta_byte_flags(mask); sel != 0; sel &= sel - 1) {
                const unsigned w = static_cast<unsigned>(std::countr_zero(sel));
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                const __m128i v = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(blk + 8 * w));
                const __m128i idx = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(&delta_shuffle.gather[bits]));
                _mm_storel_epi64(reinterpret_cast<__m128i*>(p), _mm_shuffle_epi8(v, idx));
                p += delta_shuffle.count[bits];
            }
            return p;
        }
        XBUFFER_DELTA_SSSE3 inline const char* delta_get_masked_shuffle(char* blk, const char* src,
                                                                         std::uint64_t mask) noexcept {
            for (std::uint64_t sel = delta_byte_flags(mask); sel != 0; sel &= sel - 1) {
                const unsigned w = static_cast<unsigned>(std::countr_zero(sel));
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                char* word = blk + 8 * w;
                const __m128i pair = _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(src)),
                                                        _mm_loadl_epi64(reinterpret_cast<const __m128i*>(word)));
                const __m128i idx = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(&delta_shuffle.scatter[bits]));
                _mm_storel_epi64(reinterpret_cast<__m128i*>(word), _mm_shuffle_epi8(pair, idx));
                src += delta_shuffle.count[bits];
            }
            return src;
        }
        XBUFFER_DELTA_SSSE3 inline const char* delta_set_masked_shuffle(char* blk, const char* src, std::uint64_t mask,
                                                                         std::size_t words) noexcept {
            for (std::size_t w = 0; w < words; ++w) {
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                // Bytes outside the mask come from the zero upper half.
                const __m128i idx = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(&delta_shuffle.scatter[bits]));
                const __m128i v = _mm_shuffle_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(src)), idx);
                _mm_storel_epi64(reinterpret_cast<__m128i*>(blk + 8 * w), v);
                src += delta_shuffle.count[bits];
            }
            return src;
        }
        // A block's mask from its selector and the mask bytes at q (8
        // readable), and its bit count; false when a mask byte is zero.
        XBUFFER_DELTA_SSSE3 inline bool delta_expand_mask_shuffle(const unsigned char* q, unsigned sel,
                                                                  std::uint64_t& mask, std::size_t& bits) noexcept {
            const __m128i zeros = _mm_setzero_si128();
            const __m128i idx = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(&delta_shuffle.scatter[sel]));
            // Index bytes 8 + j (no mask byte) pick zeros from the upper half.
            const __m128i v = _mm_shuffle_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(q)), idx);
            const unsigned zero = static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, zeros)));
            mask = static_cast<std::uint64_t>(_mm_cvtsi128_si64(v));
            const __m128i nibbles = _mm_set1_epi8(0x0F);
            const __m128i counts = _mm_setr_epi8(0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4);
            const __m128i per_byte =
                _mm_add_epi8(_mm_shuffle_epi8(counts, _mm_and_si128(v, nibbles)),
                             _mm_shuffle_epi8(counts, _mm_and_si128(_mm_srli_epi16(v, 4), nibbles)));
            bits = static_cast<std::size_t>(_mm_cvtsi128_si32(_mm_sad_epu8(per_byte, zeros)) & 0xFFFF);
            return (zero & sel) == 0;
        }
#elif defined(XBUFFER_DELTA_SHUFFLE_NEON)
        inline bool delta_shuffle_supported() noexcept { return true; }
        inline char* delta_put_masked_shuffle(char* p, const char* blk, std::uint64_t mask) noexcept {
            for (std::uint64_t sel = delta_byte_flags(mask); sel != 0; sel &= sel - 1) {
                const unsigned w = static_cast<unsigned>(std::countr_zero(sel));
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                const uint8x8_t v = vld1_u8(reinterpret_cast<const std::uint8_t*>(blk + 8 * w));
                const uint8x8_t idx = vcreate_u8(delta_shuffle.gather[bits]);
                vst1_u8(reinterpret_cast<std::uint8_t*>(p), vtbl1_u8(v, idx));
                p += delta_shuffle.count[bits];
            }
            return p;
        }
        inline const char* delta_get_masked_shuffle(char* blk, const char* src, std::uint64_t mask) noexcept {
            for (std::uint64_t sel = delta_byte_flags(mask); sel != 0; sel &= sel - 1) {
                const unsigned w = static_cast<unsigned>(std::countr_zero(sel));
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                auto* word = reinterpret_cast<std::uint8_t*>(blk + 8 * w);
                const uint8x16_t pair = vcombine_u8(vld1_u8(reinterpret_cast<const std::uint8_t*>(src)), vld1_u8(word));
                vst1_u8(word, vqtbl1_u8(pair, vcreate_u8(delta_shuffle.scatter[bits])));
                src += delta_shuffle.count[bits];
            }
            return src;
        }
        inline const char* delta_set_masked_shuffle(char* blk, const char* src, std::uint64_t mask,
                                                    std::size_t words) noexcept {
            for (std::size_t w = 0; w < words; ++w) {
                const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                const uint8x16_t pair = vcombine_u8(vld1_u8(reinterpret_cast<const std::uint8_t*>(src)), vdup_n_u8(0));
                vst1_u8(reinterpret_cast<std::uint8_t*>(blk + 8 * w),
                        vqtbl1_u8(pair, vcreate_u8(delta_shuffle.scatter[bits])));
                src += delta_shuffle.count[bits];
            }
            return src;
        }
        inline bool delta_expand_mask_shuffle(const unsigned char* q, unsigned sel, std::uint64_t& mask,
                                              std::size_t& bits) noexcept {
            const uint8x16_t pair = vcombine_u8(vld1_u8(q), vdup_n_u8(0));
            const uint8x8_t v = vqtbl1_u8(pair, vcreate_u8(delta_shuffle.scatter[sel]));
            mask = vget_lane_u64(vreinterpret_u64_u8(v), 0);
            bits = vaddv_u8(vcnt_u8(v));
            // Bit k: byte k of v is zero.
            const std::uint64_t zero = vget_lane_u64(vreinterpret_u64_u8(vceq_u8(v, vdup_n_u8(0))), 0);
            return (delta_byte_flags(zero) & sel) == 0;
        }
#else
        inline bool delta_shuffle_supported() noexcept { return false; }
        inline char* delta_put_masked_shuffle(char* p, const char* blk, std::uint64_t mask) noexcept {
            return delta_put_masked_plain(p, blk, mask);
        }
        inline const char* delta_get_masked_shuffle(char* blk, const char* src, std::uint64_t mask) noexcept {
            return delta_get_masked_plain(blk, src, mask);
        }
        inline const char* delta_set_masked_shuffle(char* blk, const char* src, std::uint64_t mask,
                                                    std::size_t words) noexcept {
            std::memset(blk, 0, 8 * words);
            return delta_get_masked_plain(blk, src, mask);
        }
        inline bool delta_expand_mask_shuffle(const unsigned char*, unsigned, std::uint64_t&, std::size_t&) noexcept {
            return false;
        }
#endif

        // Writes block bytes of `mask` from blk; returns the end. The output
        // has 8 bytes of room past the bytes written.
        inline char* delta_put_masked(char* p, const char* blk, std::uint64_t mask) noexcept {
            return delta_shuffle_supported() ? delta_put_masked_shuffle(p, blk, mask)
                                             : delta_put_masked_plain(p, blk, mask);
        }
        // The inverse: writes the bytes of `mask` into blk from src (src_end:
        // the end of the readable input); returns the end of src.
        inline const char* delta_get_masked(char* blk, const char* src, std::uint64_t mask,
                                            const char* src_end) noexcept {
            if (mask == ~std::uint64_t(0)) {
                std::memcpy(blk, src, delta_block);
                return src + delta_block;
            }
            if (src_end - src >= std::ptrdiff_t(delta_block + 8) && delta_shuffle_supported())
                return delta_get_masked_shuffle(blk, src, mask);
            return delta_get_masked_plain(blk, src, mask);
        }
        // Like delta_get_masked into the first `words` words of blk, with
        // the bytes outside the mask set to zero (the mask lies in them).
        inline const char* delta_set_masked(char* blk, const char* src, std::uint64_t mask, std::size_t words,
                                            const char* src_end) noexcept {
            if (mask == ~std::uint64_t(0)) {
                std::memcpy(blk, src, delta_block);
                return src + delta_block;
            }
            if (src_end - src >= std::ptrdiff_t(delta_block + 8) && delta_shuffle_supported())
                return delta_set_masked_shuffle(blk, src, mask, words);
            std::memset(blk, 0, 8 * words);
            return delta_get_masked_plain(blk, src, mask);
        }

        // A clock reading. Not <chrono>: in C++20 it brings <format>, about a second of
        // compile time in every file that includes the library.
        inline std::uint64_t clock_noise() noexcept {
#if defined(_WIN32)
            LARGE_INTEGER ticks{};
            (void)::QueryPerformanceCounter(&ticks);
            return static_cast<std::uint64_t>(ticks.QuadPart);
#else
            ::timespec now{};
            (void)::clock_gettime(CLOCK_MONOTONIC, &now);
            return static_cast<std::uint64_t>(now.tv_sec) * 1000000000u + static_cast<std::uint64_t>(now.tv_nsec);
#endif
        }

        // Once per stream: out of line, so its frame stays out of the per-message paths.
        XBUFFER_DETAIL_COLD inline std::uint64_t new_delta_stream() noexcept {
            static std::atomic<std::uint64_t> counter{0};
            std::uint64_t x = counter.fetch_add(1, std::memory_order_relaxed) * 0x9E3779B97F4A7C15ull;
            x ^= clock_noise();
            x ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&counter)) << 16;
            // splitmix64 finalizer
            x += 0x9E3779B97F4A7C15ull;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
            x ^= x >> 31;
            return x != 0 ? x : 1;
        }

        // A container head's elements (a nonzero data_delta).
        template <typename T>
        const T* delta_heap_data(const std::int32_t& delta) noexcept {
            return reinterpret_cast<const T*>(reinterpret_cast<const char*>(&delta) + delta);
        }

        // What writing one delta needs while it runs (changed blocks; a run frame's runs). One
        // delta per thread at a time, so the thread's baselines share one.
        struct DeltaSendScratch {
            DeltaBlockBuffer blocks;
            std::vector<DeltaTouchRun> runs;  // XDeltaRecord::touches: the runs to send
            void release() noexcept {
                blocks.release();
                std::vector<DeltaTouchRun>().swap(runs);
            }
        };
        // What applying one delta needs while it runs: the delta with room
        // past its end, the bytes it overwrites, its blocks or runs. One per
        // thread, shared by its cursors: the next delta finds it in cache and
        // a thousand replicas keep one copy. List storage: a std::vector of a
        // trivial type, count kept by the caller, doubled (at least 16) when
        // full, never shrunk.
        template <typename V>
        XBUFFER_DETAIL_NOINLINE typename V::value_type* delta_scratch_grow(V& v, std::size_t& cap) {
            v.resize((std::max)(std::size_t(16u), 2u * cap));
            cap = v.size();
            return v.data();
        }
        struct DeltaReceiveScratch {
            std::vector<char> undo;
            std::vector<char> input;  // a small delta, copied with room past its end
            std::vector<DeltaBlockRef> blocks;
            std::vector<DeltaRunRef> runs;
            // The delta the last general apply refused for the maximum and
            // its used size (0: none; XReceiver on trusted links raises the
            // maximum and applies the same delta again: the caller's bytes,
            // valid during its call).
            std::span<const std::byte> refused_delta;
            std::uint32_t refused_used = 0;
            void release() noexcept {
                std::vector<char>().swap(undo);
                std::vector<char>().swap(input);
                std::vector<DeltaBlockRef>().swap(blocks);
                std::vector<DeltaRunRef>().swap(runs);
            }
        };
#if XBUFFER_THREAD_CACHES
        inline bool& delta_thread_scratch_available() noexcept {
            static thread_local bool available = true;  // trivial: outlives the scratch
            return available;
        }
        struct DeltaThreadScratch {
            DeltaSendScratch send;
            DeltaReceiveScratch receive;
            ~DeltaThreadScratch() { delta_thread_scratch_available() = false; }
        };
        // Null once the thread's scratch is destroyed (a later thread_local
        // destructor uses its baseline's or cursor's own).
        inline DeltaThreadScratch* delta_thread_scratch() noexcept {
            if (!delta_thread_scratch_available()) return nullptr;
            static thread_local DeltaThreadScratch scratch;
            return &scratch;
        }
#else
        struct DeltaThreadScratch {
            DeltaSendScratch send;
            DeltaReceiveScratch receive;
        };
        constexpr DeltaThreadScratch* delta_thread_scratch() noexcept { return nullptr; }
#endif
    } // namespace detail

    /// What a baseline records of the state its receiver holds.
    enum class XDeltaRecord : std::uint8_t {
        /// A copy of the payload: a delta carries exactly the bytes that
        /// differ from it (by comparing, or among the touched blocks with
        /// XDeltaOptions::touched_only). Memory: one copy of the used
        /// bytes.
        copy,
        /// No copy: a delta carries every byte the buffer's touch() marks
        /// name since this baseline's last delta (touched_only implied; the
        /// allocator's writes count), plus the nonzero bytes past the
        /// receiver's used size, as runs (a run frame). Touched but
        /// unchanged bytes go too. Where the touches cannot say (first
        /// delta, replaced content, a restarted log), the delta is a key
        /// delta. For senders whose few changes are touched exactly.
        touches,
    };

    namespace detail {
        // The short path token: a copied or moved baseline starts without one
        // and a moved-from one loses it, so the token stays with the one
        // baseline that paired (two would each send the same touches once).
        struct DeltaToken {
            std::uint64_t v = 0;
            DeltaToken() = default;
            DeltaToken(const DeltaToken&) noexcept {}
            DeltaToken(DeltaToken&& other) noexcept { other.v = 0; }
            DeltaToken& operator=(const DeltaToken&) noexcept {
                v = 0;
                return *this;
            }
            DeltaToken& operator=(DeltaToken&& other) noexcept {
                v = 0;
                other.v = 0;
                return *this;
            }
        };
    }

    /// Sender side of one delta stream: the state one receiver (or a group
    /// that always gets the same deltas) holds, by default as a copy of its
    /// payload (XDeltaRecord).
    class XDeltaBaseline {
    public:
        XDeltaBaseline() = default;
        /// A stream id chosen by the caller (nonzero); by default one is drawn
        /// on the first delta.
        explicit XDeltaBaseline(std::uint64_t stream) noexcept : stream_(stream) {}
        explicit XDeltaBaseline(XDeltaRecord record, std::uint64_t stream = 0) noexcept
            : stream_(stream), record_(record) {}

        /// No state recorded: the next delta is a key delta.
        bool empty() const noexcept { return used_ == 0; }
        XDeltaRecord record() const noexcept { return record_; }
        std::uint64_t stream() const noexcept { return stream_; }
        /// Version of the last delta written (0: none yet).
        std::uint32_t version() const noexcept { return version_; }
        /// Bytes of the recorded payload copy (0 for XDeltaRecord::touches).
        std::size_t recorded_bytes() const noexcept { return payload_.size(); }
        /// Forget the recorded state (the receiver asks for a resync): the
        /// next delta is a key delta. The version keeps counting, so earlier
        /// deltas never apply after it.
        void reset() noexcept {
            payload_.clear();
            touch_log_ = 0;
            token_.v = 0;
            pending_.clear();
            pending_stats_ = XDeltaStats{};
            used_ = 0;
        }
        /// A key delta of the recorded state at this stream and version, for a
        /// late joiner of a shared baseline: applied to any buffer it makes the
        /// receiver hold what the others hold. The baseline does not advance.
        /// Requires !empty() and XDeltaRecord::copy.
        void key_delta_into(std::string& out, XDeltaOptions options = {}) const;
        std::string key_delta(XDeltaOptions options = {}) const {
            std::string out;
            key_delta_into(out, options);
            return out;
        }
        /// Non-throwing key_delta_into / key_delta (safe in -fno-exceptions builds).
        XStatus try_key_delta_into(std::string& out, XDeltaOptions options = {}) const;
        XResult<std::string> try_key_delta(XDeltaOptions options = {}) const {
            std::string out;
            XStatus status = try_key_delta_into(out, options);
            if (!status) return std::move(status).error();
            return XResult<std::string>(std::move(out));
        }
        /// reset() and return the copy's memory, and the scratch the calling
        /// thread's baselines share.
        void release() noexcept {
            reset();
            payload_.release();
            std::string().swap(pending_);
            own_scratch_.release();
#if XBUFFER_DETAIL_BIG_ENDIAN
            wire_image_.release();
#endif
            if (detail::DeltaThreadScratch* s = detail::delta_thread_scratch()) s->send.release();
        }

    private:
        friend struct detail::DeltaAccess;
        // The short path token (the paired log's, mixed with epoch and
        // root type; 0: none). First, with what that path reads.
        detail::DeltaToken token_;
        std::uint64_t stream_ = 0;
        std::uint32_t version_ = 0;
        std::uint64_t schema_hash_ = 0;                   // fingerprint of the recorded root type
        std::uint64_t root_type_id_ = 0;
        std::size_t used_ = 0;                            // the receiver's used_end (0: nothing recorded)
        XDeltaRecord record_ = XDeltaRecord::copy;
        detail::DeltaCopy payload_;  // [0, used_end) as the receiver holds it ([0, 32) unused)
        // touched_only: the touch log of the buffer the last delta came from
        // (0: none) and the stamp it had then (touches since have a later one).
        std::uint64_t touch_log_ = 0;
        std::uint32_t touch_stamp_ = 0;
        // A delta written for a caller's buffer it did not fit, given next.
        std::string pending_;
        XDeltaStats pending_stats_;
        // Used instead of the thread's shared scratch where there is none
        // (XBUFFER_THREAD_CACHES 0, or after the thread's is destroyed).
        detail::DeltaSendScratch own_scratch_;
#if XBUFFER_DETAIL_BIG_ENDIAN
        // The little-endian copy of the image a delta is computed from.
        detail::DeltaCopy wire_image_;
#endif
    };

    /// Receiver side of one delta stream: the state the buffer holds
    /// (stream, version, root type). Apply scratch is shared by the thread's cursors and kept, so
    /// applying does not allocate per message once grown.
    class XDeltaCursor {
    public:
        /// No key delta applied yet (or the last one was rejected): only a key
        /// delta applies.
        bool empty() const noexcept { return version_ == 0; }
        std::uint64_t stream() const noexcept { return stream_; }
        std::uint32_t version() const noexcept { return version_; }
        /// What was checked for the last delta applied.
        XDeltaCheck last_check() const noexcept { return last_check_; }
        /// Forget the state: only a key delta applies next.
        void clear() noexcept {
            stream_ = 0;
            version_ = 0;
            schema_hash_ = 0;
            root_type_id_ = 0;
        }
        /// Frees the scratch, including the thread's shared one.
        void release_scratch() noexcept {
            own_scratch_.release();
            if (detail::DeltaThreadScratch* s = detail::delta_thread_scratch()) s->receive.release();
#if XBUFFER_DETAIL_BIG_ENDIAN
            saved_image_.release();
#endif
        }

    private:
        friend struct detail::DeltaAccess;
        std::uint64_t stream_ = 0;
        std::uint32_t version_ = 0;
        std::uint64_t schema_hash_ = 0;
        std::uint64_t root_type_id_ = 0;
        XDeltaCheck last_check_ = XDeltaCheck::key;
        // Used instead of the thread's shared scratch where there is none
        // (XBUFFER_THREAD_CACHES 0, or after the thread's is destroyed).
        detail::DeltaReceiveScratch own_scratch_;
#if XBUFFER_DETAIL_DELTA_WIRE_PATH
        // The image as it was before the delta being applied.
        detail::DeltaCopy saved_image_;
#endif
    };

    namespace detail {
        struct DeltaAccess {
            static constexpr std::size_t payload_begin = XWIRE_PAYLOAD_BEGIN;
            static DeltaSendScratch& send_scratch(XDeltaBaseline& b) noexcept {
                if (DeltaThreadScratch* s = delta_thread_scratch()) return s->send;
                return b.own_scratch_;
            }
            static DeltaReceiveScratch& receive_scratch(XDeltaCursor& c) noexcept {
                if (DeltaThreadScratch* s = delta_thread_scratch()) return s->receive;
                return c.own_scratch_;
            }
            // The delta the call just made refused for the maximum and its
            // used size (0: none), taken once.
            struct RefusedDelta {
                std::span<const std::byte> delta;
                std::size_t used = 0;
            };
            static RefusedDelta take_refused(XDeltaCursor& c) noexcept {
                DeltaReceiveScratch& s = receive_scratch(c);
                return {s.refused_delta, std::exchange(s.refused_used, 0u)};
            }
            // Deltas up to delta_padded_max bytes are read from a copy with
            // delta_padding bytes of room (a whole block plus a word).
            static constexpr std::size_t delta_padded_max = 4096;
            static constexpr std::size_t delta_padding = delta_block + 8;

            // ---- short paths --------------------------------------------------
            // Sender: a delta from a touches baseline whose log lists every touch
            // since its last delta, nothing else to send (publish_touches).
            // Admitting receiver: a run frame with no other flag and at most
            // delta_small_runs runs (apply_runs_small), a block frame with no
            // flags and at most delta_small_blocks blocks (apply_small). Each
            // writes and accepts exactly what the general path does
            // (tests/test_delta_small.cpp compares them byte for byte).
            static constexpr std::uint32_t delta_small_blocks = 8;
            static constexpr std::uint32_t delta_small_runs = 16;
#if defined(XBUFFER_TEST_DELTA_WIRE_PATH) && !XBUFFER_DETAIL_BIG_ENDIAN
            // Test hook (XBUFFER_TEST_DELTA_WIRE_PATH): while set, this
            // thread's deltas apply through the big-endian receive path.
            static bool& test_wire_path() noexcept {
                static thread_local bool on = false;
                return on;
            }
#endif

            // The first image byte a delta writes: the header's free_dir and
            // free_bytes, then the payload ([0, 32) never changes).
            static constexpr std::size_t delta_begin = XDELTA_IMAGE_BEGIN;
            static_assert(delta_begin == XBufferCore::inband_dir_at && payload_begin == 40);
            // A stream's root type, folded into the short path's one
            // compare. Its top bit is set and an epoch's is clear, so a log
            // without a token never matches a baseline without one.
            template <typename T>
            static XBUFFER_DETAIL_INLINE std::uint64_t type_mix(const XBufferCore& core) noexcept {
                return ((root_schema_hash<T>(core) * 0x9E3779B97F4A7C15ull) ^ root_type_id_of<T>(core)) |
                       (std::uint64_t(1) << 63);
            }
            // The token baseline b holds while the short path applies to it.
            static XBUFFER_DETAIL_INLINE std::uint64_t token_of(const XBufferCore& core, const DeltaTouchLog& log,
                                                               std::uint64_t mix) noexcept {
                return log.token ^ core.epoch() ^ mix;
            }
            template <typename T>
            static XBUFFER_DETAIL_INLINE std::uint64_t token_of(const XBufferCore& core, const DeltaTouchLog& log) noexcept {
                return token_of(core, log, type_mix<T>(core));
            }
            static std::uint32_t used_of(const char* image) noexcept {
                std::uint32_t used;
                std::memcpy(&used, image + offsetof(XBufferCore::arena_header, used_end), sizeof(used));
                return used;
            }

            // ---- run frames (XDELTA_FLAG_RUNS) --------------------------------
            static constexpr std::uint32_t run_frame_word(std::uint32_t flags) noexcept {
                return std::uint32_t('X') | (std::uint32_t('D') << 8) |
                       (((XDELTA_FORMAT_MAJOR << 4) | XDELTA_FORMAT_MINOR) << 16) | (flags << 24);
            }
            // A varint, its values of one and two bytes inline.
            XBUFFER_DETAIL_INLINE static char* put_varint_short(char* p, std::uint32_t v) noexcept {
                if (v < 0x80u) [[likely]] {
                    *p = static_cast<char>(v);
                    return p + 1;
                }
                if (v < 0x4000u) {
                    p[0] = static_cast<char>(v | 0x80u);
                    p[1] = static_cast<char>(v >> 7);
                    return p + 2;
                }
                return put_varint_long(p, v);
            }
            XBUFFER_DETAIL_NOINLINE static char* put_varint_long(char* p, std::uint32_t v) noexcept {
                return delta_put_varint(p, v);
            }
            // n bytes (n > 0); the short runs of single fields with
            // overlapping fixed-size moves instead of a call.
            XBUFFER_DETAIL_INLINE static void copy_run(char* d, const char* s, std::size_t n) noexcept {
                if (n < 4u) [[likely]] {
                    // 1 to 3 bytes (runs are nonempty): the first, the
                    // middle, the last.
                    const char a = s[0], b = s[n >> 1], c = s[n - 1u];
                    d[0] = a;
                    d[n >> 1] = b;
                    d[n - 1u] = c;
                } else if (n <= 8u) {
                    std::uint32_t a, b;
                    std::memcpy(&a, s, 4);
                    std::memcpy(&b, s + n - 4u, 4);
                    std::memcpy(d, &a, 4);
                    std::memcpy(d + n - 4u, &b, 4);
                } else if (n <= 16u) {
                    std::uint64_t a, b;
                    std::memcpy(&a, s, 8);
                    std::memcpy(&b, s + n - 8u, 8);
                    std::memcpy(d, &a, 8);
                    std::memcpy(d + n - 8u, &b, 8);
                } else {
                    std::memcpy(d, s, n);
                }
            }

            // The run frame of touches baseline b when its log lists every
            // touch since b's last delta and nothing else is to be sent (no
            // digest or whole blocks; the callers check): written into [out,
            // out + room) when it fits, size in n (0: nothing touched,
            // version stays). False, nothing sent, when the path does not
            // apply or the frame may not fit. With stats: runs and bytes.
            template <typename T>
            XBUFFER_DETAIL_INLINE static bool publish_touches(XBufferCore& core, XDeltaBaseline& b, char* out,
                                                              std::size_t room, std::size_t& n,
                                                              XDeltaStats* stats = nullptr) noexcept {
                // A big-endian host sends from a little-endian copy: the
                // general path.
                if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) return false;
                DeltaTouchLog* const log = core.touch_log_.get();
                // One compare: the log is paired with b alone, for this
                // content and type, lists everything touched since, and the
                // buffer has no recorded failure.
                if (log == nullptr || token_of<T>(core, *log) != b.token_.v) [[unlikely]] return false;
                const std::uint32_t listed = log->listed;
                const char* const image = core.data();
                if (used_of(image) != b.used_) [[unlikely]] return false;
                if (listed != 1u) [[unlikely]] {
                    n = listed == 0 ? 0 : publish_list(*log, b, image, out, room, stats);
                    return n != SIZE_MAX;
                }
                // One run (one field set): inside [32, used), as every
                // listed run is.
                const DeltaTouchRun run = log->runs[0];
                if (XDELTA_RUN_HEADER + 10u + run.bytes > room) [[unlikely]] return false;
                const std::uint32_t version = b.version_ + 1u;
                write_run_header(out, b.stream_, version);
                char* p = put_varint_short(out + XDELTA_RUN_HEADER, run.at - static_cast<std::uint32_t>(delta_begin));
                p = put_varint_short(p, run.bytes);
                copy_run(p, image + run.at, run.bytes);
                sent_touches(*log, b, version);
                if (stats) {
                    stats->blocks = 1;
                    stats->changed_bytes = run.bytes;
                }
                n = std::size_t(p - out) + run.bytes;
                return true;
            }
            XBUFFER_DETAIL_INLINE static void write_run_header(char* out, std::uint64_t stream,
                                                               std::uint32_t version) noexcept {
                constexpr std::uint32_t word = run_frame_word(XDELTA_FLAG_RUNS);
                std::memcpy(out, &word, 4);
                std::memcpy(out + 4, &stream, 8);
                std::memcpy(out + 12, &version, 4);
            }
            // The listed touches went out as b's delta `version`.
            XBUFFER_DETAIL_INLINE static void sent_touches(DeltaTouchLog& log, XDeltaBaseline& b,
                                                           std::uint32_t version) noexcept {
                b.version_ = version;
                // Versions are exhausted: the next delta starts a new stream.
                if (version == UINT32_MAX) [[unlikely]] b.token_.v = 0;
                log.next_listed_period();
            }
            // More than one run: sorted, merged where they meet (in the
            // log too), then written as one run is.
            XBUFFER_DETAIL_NOINLINE static std::size_t publish_list(DeltaTouchLog& log, XDeltaBaseline& b,
                                                                    const char* image, char* out, std::size_t room,
                                                                    XDeltaStats* stats) noexcept {
                DeltaTouchRun* const r = log.runs;
                const std::uint32_t n = log.listed;
                // In touch order, which is mostly by offset: insertion sort.
                for (std::uint32_t i = 1; i < n; ++i) {
                    if (r[i - 1].at <= r[i].at) [[likely]] continue;
                    const DeltaTouchRun x = r[i];
                    std::uint32_t j = i;
                    for (; j > 0 && r[j - 1].at > x.at; --j) r[j] = r[j - 1];
                    r[j] = x;
                }
                std::uint32_t w = 0;
                for (std::uint32_t i = 1; i < n; ++i) {
                    const std::uint32_t end = r[w].at + r[w].bytes;
                    if (r[i].at <= end) {
                        if (r[i].at + r[i].bytes > end) r[w].bytes = r[i].at + r[i].bytes - r[w].at;
                    } else {
                        r[++w] = r[i];
                    }
                }
                log.listed = ++w;
                std::size_t bound = XDELTA_RUN_HEADER;
                std::uint64_t bytes = 0;
                for (std::uint32_t k = 0; k < w; ++k) bytes += r[k].bytes;
                bound += 10u * std::size_t(w) + static_cast<std::size_t>(bytes);
                if (bound > room) return SIZE_MAX;
                const std::uint32_t version = b.version_ + 1u;
                write_run_header(out, b.stream_, version);
                char* p = out + XDELTA_RUN_HEADER;
                std::uint32_t at = static_cast<std::uint32_t>(delta_begin);
                for (std::uint32_t k = 0; k < w; ++k) {
                    p = put_varint_short(p, r[k].at - at);
                    p = put_varint_short(p, r[k].bytes);
                    copy_run(p, image + r[k].at, r[k].bytes);
                    p += r[k].bytes;
                    at = r[k].at + r[k].bytes;
                }
                sent_touches(log, b, version);
                if (stats) {
                    stats->blocks = w;
                    stats->changed_bytes = bytes;
                }
                return std::size_t(p - out);
            }
            // publish_touches into a string; false (out cleared) when it does
            // not apply.
            template <typename T>
            XBUFFER_DETAIL_INLINE static bool publish_touches(XBufferCore& core, XDeltaBaseline& b, std::string& out,
                                                              XDeltaStats& stats) {
                if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) return false;
                const DeltaTouchLog* const log = core.touch_log_.get();
                if (log == nullptr || token_of<T>(core, *log) != b.token_.v) [[unlikely]] return false;
                std::size_t bound = XDELTA_RUN_HEADER;
                const std::uint32_t listed = log->listed;
                if (listed == 1u) [[likely]] bound += 10u + log->runs[0].bytes;
                else for (std::uint32_t k = 0; k < listed; ++k) bound += 10u + log->runs[k].bytes;
                std::size_t n = 0;
                bool sent = false;
#if defined(__cpp_lib_string_resize_and_overwrite) && __cpp_lib_string_resize_and_overwrite >= 202110L
                out.resize_and_overwrite(bound, [&](char* p, std::size_t room) noexcept {
                    sent = publish_touches<T>(core, b, p, room, n, &stats);
                    return sent ? n : 0u;
                });
#else
                out.resize(bound);
                sent = publish_touches<T>(core, b, out.data(), out.size(), n, &stats);
                out.resize(sent ? n : 0u);
#endif
                if (!sent) return false;
                if (n == 0) stats.empty = true;
                else stats.delta_bytes = n;
                return true;
            }

            // A delta that did not fit the caller's buffer: kept, and
            // given first by the next save_delta_into (short path off
            // meanwhile).
            static bool has_pending(const XDeltaBaseline& b) noexcept { return !b.pending_.empty(); }
            static XDeltaStats take_pending(XDeltaBaseline& b, std::string& out) {
                out.swap(b.pending_);
                b.pending_.clear();
                XDeltaStats stats = b.pending_stats_;
                b.pending_stats_ = XDeltaStats{};
                return stats;
            }
            // XDeltaOptions as one word for the fallback calls (some
            // compilers build an aggregate argument in memory ahead of
            // the short path).
            XBUFFER_DETAIL_INLINE static std::uint32_t options_word(XDeltaOptions o) noexcept {
                return std::uint32_t(o.digest) | std::uint32_t(o.touched_only) << 1 | std::uint32_t(o.whole_blocks) << 2;
            }
            template <typename T>
            XBUFFER_DETAIL_NOINLINE static vstatus save_into_span_v(XUntypedBuffer& xbuf, std::span<char> out,
                                                                    XDeltaBaseline& b, std::uint32_t word,
                                                                    std::size_t& out_size) {
                const XDeltaOptions options{(word & 1u) != 0, (word & 2u) != 0, (word & 4u) != 0};
                std::string& delta = b.pending_;
                if (delta.empty()) {
                    XDeltaStats stats{};
                    XBUFFER_VTRY(xbuf.template save_delta_into_general_v<T>(delta, b, options, stats));
                    b.pending_stats_ = stats;
                    if (delta.empty()) {
                        out_size = 0;
                        return vok();
                    }
                } else if (xbuf.emit_failed()) [[unlikely]] {
                    // A recorded failure refuses as the string overload does;
                    // the queued delta stays for a retry after clear_error().
                    std::string unused_output;
                    return xbuf.refuse_failed_emit_v_slow(unused_output);
                }
                const std::size_t n = delta.size();
                if (n <= out.size()) {
                    std::memcpy(out.data(), delta.data(), n);
                    delta.clear();
                    b.pending_stats_ = XDeltaStats{};
                } else {
                    b.token_.v = 0;
                }
                out_size = n;
                return vok();
            }

            template <typename T>
            XBUFFER_DETAIL_NOINLINE static std::size_t save_into_span(XUntypedBuffer& xbuf, std::span<char> out,
                                                                      XDeltaBaseline& b, std::uint32_t word) {
                const XDeltaOptions options{(word & 1u) != 0, (word & 2u) != 0, (word & 4u) != 0};
                std::string& delta = b.pending_;
                if (delta.empty()) {
                    b.pending_stats_ = xbuf.template save_delta_into<T>(delta, b, options);
                    if (delta.empty()) return 0;
                } else if (xbuf.emit_failed()) [[unlikely]] {
                    std::string unused_output;
                    xbuf.refuse_failed_emit_slow(unused_output);
                    return 0;
                }
                const std::size_t n = delta.size();
                if (n <= out.size()) {
                    std::memcpy(out.data(), delta.data(), n);
                    delta.clear();
                    b.pending_stats_ = XDeltaStats{};
                } else {
                    b.token_.v = 0;
                }
                return n;
            }

            // The runs a delta of touches baseline b sends: bytes touched
            // since its last delta (from the list, or whole blocks from the
            // stamps) below both used sizes, and the nonzero bytes past its
            // used size, sorted, merged, inside [32, used). whole_blocks
            // widens each run to its blocks. Returns the bytes.
            static std::uint64_t touched_runs(const XDeltaBaseline& b, const DeltaTouchLog& log, const char* cur,
                                              std::size_t base_used, std::size_t used, bool whole_blocks,
                                              std::vector<DeltaTouchRun>& runs) {
                runs.clear();
                const std::size_t below = std::min(base_used, used);
                const auto add = [&](std::size_t at, std::size_t end, std::size_t limit) {
                    if (whole_blocks) {
                        at = at / delta_block * delta_block;
                        end = (end + delta_block - 1) / delta_block * delta_block;
                    }
                    at = std::max(at, delta_begin);
                    end = std::min(end, limit);
                    if (at < end) runs.push_back({static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(end - at)});
                };
                if (listed_since(log, b.touch_stamp_)) {
                    for (std::uint32_t k = 0; k < log.listed; ++k)
                        add(log.runs[k].at, std::size_t(log.runs[k].at) + log.runs[k].bytes, below);
                } else {
                    const std::size_t stamped = std::min((below + delta_block - 1) / delta_block, log.stamps.size());
                    const std::uint32_t since = b.touch_stamp_;
                    log.for_each_stamped(stamped, since, [&](std::size_t first, std::size_t last) {
                        add(first * delta_block, last * delta_block, below);
                    });
                }
                if (used > base_used) {
                    // Past the receiver's used size its bytes are zero: the
                    // nonzero words (used sizes are 8-aligned).
                    for (std::size_t at = std::max(base_used, delta_begin); at < used; at += 8) {
                        if (delta_load64(cur + at) == 0) continue;
                        std::size_t end = at + 8;
                        while (end < used && delta_load64(cur + end) != 0) end += 8;
                        add(at, end, used);
                        at = end;
                    }
                }
                // By offset (the list is short and mostly in order), merged.
                DeltaTouchRun* r = runs.data();
                const std::size_t n = runs.size();
                for (std::size_t i = 1; i < n; ++i) {
                    if (r[i - 1].at <= r[i].at) continue;
                    const DeltaTouchRun x = r[i];
                    std::size_t j = i;
                    for (; j > 0 && r[j - 1].at > x.at; --j) r[j] = r[j - 1];
                    r[j] = x;
                }
                std::size_t w = 0;
                std::uint64_t bytes = 0;
                for (std::size_t i = 0; i < n; ++i) {
                    if (w != 0 && r[i].at <= r[w - 1].at + r[w - 1].bytes) {
                        const std::uint32_t end = std::max(r[w - 1].at + r[w - 1].bytes, r[i].at + r[i].bytes);
                        r[w - 1].bytes = end - r[w - 1].at;
                    } else {
                        r[w++] = r[i];
                    }
                }
                runs.resize(w);
                for (const DeltaTouchRun& x : runs) bytes += x.bytes;
                return bytes;
            }

            // Writes a run frame: header (EXTENT the used size, DIGEST of
            // src's [32, used)), then the runs (sorted, disjoint, inside [32,
            // used)) with their bytes from src.
            static vstatus write_run_frame_v(std::string& out, std::uint32_t flags, std::uint64_t stream,
                                             std::uint32_t version, std::size_t used, const char* src,
                                             std::span<const DeltaTouchRun> runs, std::uint64_t bytes) {
                std::size_t size = XDELTA_RUN_HEADER + static_cast<std::size_t>(bytes);
                if (flags & XDELTA_FLAG_EXTENT)
                    size += delta_varint_size(static_cast<std::uint32_t>((used - payload_begin) / 8u));
                if (flags & XDELTA_FLAG_DIGEST) size += 8u;
                std::size_t prev = delta_begin;
                for (const DeltaTouchRun& r : runs) {
                    size += delta_varint_size(static_cast<std::uint32_t>(r.at - prev)) + delta_varint_size(r.bytes);
                    prev = std::size_t(r.at) + r.bytes;
                }
                if (size > out.max_size())
                    XBUFFER_VFAIL_STD(std::length_error, XErrc::length_error,
                                      "save_delta<T>(): output size exceeds string limit");
                const auto emit = [&](char* p) noexcept {
                    const std::uint32_t word = run_frame_word(flags);
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                        delta_store_le(p, word);
                        delta_store_le(p + 4, stream);
                        delta_store_le(p + 12, version);
                    } else {
                        std::memcpy(p, &word, 4);
                        std::memcpy(p + 4, &stream, 8);
                        std::memcpy(p + 12, &version, 4);
                    }
                    p += XDELTA_RUN_HEADER;
                    if (flags & XDELTA_FLAG_EXTENT)
                        p = delta_put_varint(p, static_cast<std::uint32_t>((used - payload_begin) / 8u));
                    if (flags & XDELTA_FLAG_DIGEST) {
                        const std::uint64_t d = xxh64(src + delta_begin, used - delta_begin);
                        if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) delta_store_le(p, d);
                        else std::memcpy(p, &d, 8);
                        p += 8;
                    }
                    std::size_t at = delta_begin;
                    for (const DeltaTouchRun& r : runs) {
                        p = put_varint_short(p, static_cast<std::uint32_t>(r.at - at));
                        p = put_varint_short(p, r.bytes);
                        copy_run(p, src + r.at, r.bytes);
                        p += r.bytes;
                        at = std::size_t(r.at) + r.bytes;
                    }
                };
#if defined(__cpp_lib_string_resize_and_overwrite) && __cpp_lib_string_resize_and_overwrite >= 202110L
                out.resize_and_overwrite(size, [&](char* p, std::size_t) noexcept {
                    emit(p);
                    return size;
                });
#else
                out.resize(size);
                emit(out.data());
#endif
                return vok();
            }

            // Block ranges of the log's runs below block `below`, merged,
            // into r (room for run_capacity); returns their count (a
            // touched_only delta of a copy baseline compares them).
            struct DeltaBlockRange { std::size_t first, second; };
            static std::size_t listed_block_ranges(const DeltaTouchLog& log, std::size_t below,
                                                   DeltaBlockRange* r) noexcept {
                std::size_t n = 0;
                for (std::uint32_t k = 0; k < log.listed; ++k) {
                    const std::size_t first = log.runs[k].at / delta_block;
                    const std::size_t last =
                        std::min((std::size_t(log.runs[k].at) + log.runs[k].bytes - 1u) / delta_block + 1u, below);
                    if (first >= last) continue;
                    if (n != 0 && first >= r[n - 1].first && first <= r[n - 1].second) [[likely]] {
                        r[n - 1].second = std::max(r[n - 1].second, last);  // touched in order
                        continue;
                    }
                    std::size_t j = n++;
                    for (; j > 0 && r[j - 1].first > first; --j) r[j] = r[j - 1];
                    r[j] = {first, last};
                }
                std::size_t w = 0;
                for (std::size_t i = 0; i < n; ++i) {
                    if (w != 0 && r[i].first <= r[w - 1].second) r[w - 1].second = std::max(r[w - 1].second, r[i].second);
                    else r[w++] = r[i];
                }
                return w;
            }

            template <typename T>
            static vstatus encode_v(XUntypedBuffer& xbuf, std::string& out, XDeltaBaseline& b, XDeltaOptions options,
                                    XDeltaStats& out_stats) {
                XBufferCore& core = xbuf;
                if (!b.pending_.empty()) [[unlikely]] {
                    out_stats = take_pending(b, out);
                    return vok();
                }
                if (core.tx_log()) [[unlikely]]
                    XBUFFER_VFAIL(XException, XErrc::invalid_state,
                                  "save_delta<T>(): a transaction is open; send after transact() returns");
                const char* cur = static_cast<const char*>(core.get_address());
                const auto* sm = core.arena();
                const std::size_t used = sm ? static_cast<std::size_t>(sm->used_end) : 0u;
                if (!sm || used < payload_begin || used > XBufferCore::MAX_PAYLOAD || used > core.raw_size())
                    XBUFFER_VFAIL(XException, XErrc::invalid_state, "save_delta<T>(): payload extent out of range");
#if XBUFFER_DETAIL_BIG_ENDIAN
                // The delta is of the little-endian image: a copy, converted.
                XBUFFER_VTRY(wire_copy_of<T>(b.wire_image_, cur, used, "save_delta<T>()"));
                cur = b.wire_image_.data();
#endif

                if (b.stream_ == 0) b.stream_ = new_delta_stream();
                if (b.version_ == UINT32_MAX) {
                    // Versions are exhausted: a new stream, starting with a key delta.
                    b.stream_ = new_delta_stream();
                    b.version_ = 0;
                    b.reset();
                }
                // A baseline records one root type; another type starts over.
                const std::uint64_t schema_hash = root_schema_hash<T>(core);
                const std::uint64_t root_type_id = root_type_id_of<T>(core);
                if (b.schema_hash_ != schema_hash || b.root_type_id_ != root_type_id) {
                    b.reset();
                    b.schema_hash_ = schema_hash;
                    b.root_type_id_ = root_type_id;
                }
                // A touches baseline whose touches no longer say what changed
                // starts over with a key delta.
                const bool touches = b.record_ == XDeltaRecord::touches;
                if (touches && !b.empty() && !touches_known(core, b)) b.reset();
                const bool key = b.empty();
                // The delta is written into out's storage: its line is
                // fetched while the rest runs.
                XBUFFER_DETAIL_PREFETCH_WITH_MSVC(out.data(), 1);
                DeltaSendScratch& scratch = send_scratch(b);

                // The receiver's bytes past used_end read as zero, so the copy
                // grows with zeros.
                const std::size_t base_used = b.used_;
                auto& base = b.payload_;
                if (!touches) {
                    if (key) base.assign_zero(used);
                    else if (used > base.size()) base.resize(used);
                }

                // The comparison updates the copy as it goes: on failure before
                // the delta is complete the baseline is dropped (next: a key
                // delta).
                struct DropOnFailure {
                    XDeltaBaseline* b;
                    ~DropOnFailure() {
                        if (b) b->reset();
                    }
                } drop{&b};
                DeltaTouchLog* const log = core.touch_log_.get();
                XDeltaStats stats;
                stats.key = key;
                const bool pair = options.touched_only || touches;
                const std::uint32_t version = b.version_ + 1u;
                std::uint32_t flags = (options.digest ? XDELTA_FLAG_DIGEST : 0u) |
                                      (key || used != base_used ? XDELTA_FLAG_EXTENT : 0u);
                if (touches && !key) {
                    // A run frame: the touched bytes, compared with nothing.
                    auto& runs = scratch.runs;
                    const std::uint64_t bytes =
                        touched_runs(b, *log, cur, base_used, used, options.whole_blocks, runs);
                    if (runs.empty() && used == base_used) {
                        pair_touch_log(core, b, type_mix<T>(core));
                        drop.b = nullptr;
                        out.clear();
                        stats.empty = true;
                        out_stats = stats;
                        return vok();
                    }
                    flags |= XDELTA_FLAG_RUNS;
                    XBUFFER_VTRY(write_run_frame_v(out, flags, b.stream_, version, used, cur, runs, bytes));
                    stats.blocks = static_cast<std::uint32_t>(runs.size());
                    stats.changed_bytes = bytes;
                } else {
                    // A block frame.
                    auto& blocks = scratch.blocks;
                    DeltaBlockTotals totals;
                    if (touches) {
                        totals = delta_nonzero_blocks(cur, delta_begin, used, blocks, options.whole_blocks);
                    } else if (options.touched_only && !key && touches_known(core, b)) {
                        const std::size_t count = (used + delta_block - 1) / delta_block;
                        const std::size_t grown =
                            used > base_used ? std::max(base_used, delta_begin) / delta_block : count;
                        // Blocks below both used sizes come from the touches
                        // (list or stamps); from `grown` on, every block.
                        const std::size_t below =
                            std::min((std::min(base_used, used) + delta_block - 1) / delta_block, grown);
                        if (listed_since(*log, b.touch_stamp_)) {
                            XBUFFER_INDETERMINATE DeltaBlockRange ranges[DeltaTouchLog::run_capacity];
                            const DeltaBlockRange* r = ranges;
                            const std::size_t n = listed_block_ranges(*log, below, ranges);
                            std::size_t k = 0;
                            totals = delta_scan<true>(
                                cur, base.data(), delta_begin, used, blocks,
                                [=, &k](std::size_t i) {
                                    if (i >= grown) return std::pair<std::size_t, std::size_t>(i, SIZE_MAX);
                                    while (k < n && r[k].second <= i) ++k;
                                    if (k < n) return std::pair<std::size_t, std::size_t>(std::max(r[k].first, i), r[k].second);
                                    return std::pair<std::size_t, std::size_t>(grown, SIZE_MAX);
                                },
                                options.whole_blocks);
                        } else {
                            // Blocks stamped since the last delta, as runs
                            // in the scratch's run list (unused otherwise by
                            // a copy baseline).
                            auto& runs = scratch.runs;
                            runs.clear();
                            log->for_each_stamped(std::min(below, log->stamps.size()), b.touch_stamp_,
                                                  [&](std::size_t first, std::size_t last) {
                                                      runs.push_back({static_cast<std::uint32_t>(first),
                                                                      static_cast<std::uint32_t>(last - first)});
                                                  });
                            const DeltaTouchRun* const r = runs.data();
                            const std::size_t n = runs.size();
                            std::size_t k = 0;
                            totals = delta_scan<true>(
                                cur, base.data(), delta_begin, used, blocks,
                                [=, &k](std::size_t i) {
                                    if (i >= grown) return std::pair<std::size_t, std::size_t>(i, SIZE_MAX);
                                    while (k < n && std::size_t(r[k].at) + r[k].bytes <= i) ++k;
                                    if (k < n)
                                        return std::pair<std::size_t, std::size_t>(std::max<std::size_t>(r[k].at, i),
                                                                                   std::size_t(r[k].at) + r[k].bytes);
                                    // From grown on, every block.
                                    return std::pair<std::size_t, std::size_t>(grown, SIZE_MAX);
                                },
                                options.whole_blocks);
                        }
                    } else {
                        totals = delta_diff_update(cur, base.data(), delta_begin, used, blocks, options.whole_blocks);
                    }
                    stats.compared_bytes = totals.compared;
                    if (!key && blocks.empty() && used == base_used) {
                        if (pair) pair_touch_log(core, b, type_mix<T>(core));
                        drop.b = nullptr;
                        out.clear();
                        stats.empty = true;
                        out_stats = stats;
                        return vok();
                    }
                    // One changed block whose changes are one run (a field
                    // set): a run frame, which the receiver copies. Adding a
                    // one-run mask's lowest bit carries through it and
                    // leaves no bit set.
                    std::uint64_t one = 0;
                    if (blocks.size() == 1u && !key && used == base_used && !options.digest && !options.whole_blocks)
                        one = blocks[0].whole ? ~std::uint64_t(0) : blocks[0].mask;
                    if (one != 0 && ((one + (one & (~one + 1u))) & one) == 0) {
                        const unsigned lo = unsigned(std::countr_zero(one));
                        const unsigned len = unsigned(std::countr_one(one >> lo));
                        const DeltaTouchRun run{blocks[0].offset + lo, len};
                        // flags is 0 here: no digest, the same used size.
                        XBUFFER_VTRY(write_run_frame_v(out, XDELTA_FLAG_RUNS, b.stream_, version, used, cur,
                                                       std::span<const DeltaTouchRun>(&run, 1), len));
                        stats.blocks = 1;
                        stats.changed_bytes = len;
                    } else {
                        DeltaHeader header{};
                        header.flags = flags | (key ? XDELTA_FLAG_KEY : 0u);
                        header.stream = b.stream_;
                        header.version = version;
                        header.used_bytes = static_cast<std::uint32_t>(used);
                        header.block_count = static_cast<std::uint32_t>(blocks.size());
                        XBUFFER_VTRY(write_delta_v(out, header, b.schema_hash_, b.root_type_id_, cur, blocks, totals));
                        stats.blocks = header.block_count;
                        stats.changed_bytes = totals.changed;
                    }
                }
                if (used < base.size()) base.resize(used); // shrinking never allocates
                b.used_ = used;
                b.version_ = version;
                // A key delta also pairs with a log the buffer keeps, so the
                // next touched_only delta compares only what was touched
                // since.
                if (pair || (key && log)) pair_touch_log(core, b, type_mix<T>(core));
                drop.b = nullptr;
                stats.delta_bytes = out.size();
                out_stats = stats;
                return vok();
            }

            template <typename T>
            static XDeltaStats encode(XUntypedBuffer& xbuf, std::string& out, XDeltaBaseline& b, XDeltaOptions options) {
                XDeltaStats stats{};
                XBUFFER_VREQUIRE(encode_v<T>(xbuf, out, b, options, stats));
                return stats;
            }

            // Whether the log describes the content and holds what was touched
            // since b's last delta (list, or stamps kept since).
            static bool touches_known(const XBufferCore& core, const XDeltaBaseline& b) noexcept {
                const DeltaTouchLog* log = core.touch_log_.get();
                return log && !log->lost && log->epoch == core.epoch() && b.touch_log_ == log->id &&
                       (listed_since(*log, b.touch_stamp_) || stamped_since(*log, b.touch_stamp_));
            }
            // Whether the log's list holds every touch since period `since`
            // (only the current period came since, and it did not overflow).
            static bool listed_since(const DeltaTouchLog& log, std::uint32_t since) noexcept {
                return since + 1u == log.now && log.mode != DeltaTouchLog::mode_overflow;
            }
            // Whether the stamps hold every touch since period `since`.
            static bool stamped_since(const DeltaTouchLog& log, std::uint32_t since) noexcept {
                return since + 1u >= log.stamps_from;
            }

            // ---- sender: touch marks (XDeltaOptions::touched_only) -----------
            // The buffer's touch log, made or restarted when it no longer
            // describes the content (or lost a touch); null when it cannot be
            // made (every delta then compares everything).
            static DeltaTouchLog* touch_log_for(XBufferCore& core) noexcept {
                auto& log = core.touch_log_;
                if (!log) {
                    log.reset(new (std::nothrow) DeltaTouchLog);
                    if (!log) return nullptr;
                    log->id = new_delta_stream();
                    log->epoch = core.epoch();
                    core.sync_hooks();  // proxies touch what they write from now on
                } else if (log->epoch != core.epoch() || log->lost) {
                    log->restart(core.epoch(), new_delta_stream());
                    // (A move may have left the allocator's hooks byte
                    // without the touch bit while the log was stale.)
                    core.sync_hooks();
                }
                return log.get();
            }
            // A touch of image bytes [at, at + bytes): recorded inside
            // [40, used), cut at used (bytes past a receiver's used size
            // go anyway); outside the payload it cannot be recorded (the
            // next delta compares everything).
            XBUFFER_DETAIL_INLINE static void touch_range(XBufferCore& core, DeltaTouchLog& log, const void* p,
                                                          std::size_t bytes) noexcept {
                const auto* sm = core.arena();
                if (sm == nullptr) [[unlikely]] return log.lose();
                const std::uint64_t at = std::uint64_t(static_cast<const char*>(p) - reinterpret_cast<const char*>(sm));
                const std::uint64_t used = sm->used_end;
                if (at - payload_begin < used - payload_begin && bytes <= used - at) [[likely]] {
                    if (bytes != 0) log.add(static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(bytes));
                    return;
                }
                touch_range_cut(core, log, at, bytes);
            }
            XBUFFER_DETAIL_NOINLINE static void touch_range_cut(XBufferCore& core, DeltaTouchLog& log, std::uint64_t at,
                                                                std::size_t bytes) noexcept {
                const std::uint64_t used = core.arena()->used_end, size = core.raw_size();
                if (bytes == 0) return;
                if (at < payload_begin || at > size || bytes > size - at) return log.lose();
                if (at < used) log.add(static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(used - at));
            }
            static void touch(XUntypedBuffer& xbuf, const void* p, std::size_t bytes) noexcept {
                XBufferCore& core = xbuf;
                if (DeltaTouchLog* log = core.touch_log_.get()) touch_range(core, *log, p, bytes);
            }
            // stop_delta_tracking(): the log and its memory go. Paired
            // baselines keep its id, which no new log gets, so their next
            // delta finds the touches unknown, as after lose().
            XBUFFER_DETAIL_COLD static void stop_tracking(XUntypedBuffer& xbuf) noexcept {
                XBufferCore& core = xbuf;
                core.touch_log_.reset();
                core.sync_hooks();
            }
            // The buffer holding p when it keeps a touch log (else null):
            // records that touch what they write look it up once per
            // operation. Null in a transaction too, whose commit touches
            // what it wrote (tx_touch_write_set), and a rollback nothing.
            XBUFFER_DETAIL_INLINE static XBufferCore* touch_owner(const void* p) noexcept {
                char* const payload = OwnerMap::payload_of(p);
                if (payload == nullptr) [[unlikely]] return nullptr;
                XBufferCore* const core = XBufferCore::owner_from_arena_noexcept(payload);
                return core != nullptr && core->touch_log_ && core->tx_log() == nullptr ? core : nullptr;
            }
            // A write through a proxy (xbuffer_proxy.hpp) into a buffer that
            // keeps a touch log: its bytes, and the blocks a written value's
            // strings and containers own, as touch(p, bytes) and touch(value).
            static void proxy_touch(XBufferCore& core, const void* p, std::size_t bytes) noexcept {
                if (DeltaTouchLog* log = core.touch_log_.get()) touch_range(core, *log, p, bytes);
            }
            template <typename T>
            static void proxy_touch_reached(XBufferCore& core, const T& value) noexcept {
                if (DeltaTouchLog* log = core.touch_log_.get()) touch_reached(core, *log, value);
            }
            static void proxy_touch_lost(XBufferCore& core) noexcept {
                if (DeltaTouchLog* log = core.touch_log_.get()) log->lose();
            }
            // Inside a transaction, before a write that may rewrite them:
            // every block value's strings and containers own, saved (as
            // touch_reached walks them).
            template <typename T>
            static void save_reached(const char* base, TxLog& tx, const T& value) noexcept {
                using CleanT = std::remove_cv_t<T>;
                const auto save = [&](const void* p, std::size_t bytes) noexcept {
                    tx.save(base, reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(base), bytes);
                };
                if constexpr (!wire_value_needs_validation_v<CleanT>) {
                    (void)save;
                    (void)value;
                } else if constexpr (std::is_array_v<CleanT>) {
                    for (const auto& elem : value) save_reached(base, tx, elem);
                } else if constexpr (is_fixed_string_v<CleanT>) {
                    const auto& str = static_cast<const XString&>(value);
                    if (!str.is_inline() && str.capacity_ != 0)
                        save(delta_heap_data<char>(str.data_delta), XBufferCore::arena_header::block_size(str.capacity_ + 1u));
                } else if constexpr (is_fixed_flat_set_v<CleanT> || is_fixed_flat_map_v<CleanT> ||
                                     is_fixed_vector_v<CleanT>) {
                    using Elem = typename CleanT::value_type;
                    const auto& v = static_cast<const XVectorCore<Elem>&>(value);
                    if (v.capacity_ == 0) return;
                    const Elem* data = delta_heap_data<Elem>(v.data_delta);
                    save(data, XBufferCore::arena_header::block_size(
                                   static_cast<std::uint32_t>(std::size_t(v.capacity_) * sizeof(Elem))));
                    if constexpr (wire_value_needs_validation_v<Elem>)
                        for (std::uint32_t i = 0; i < v.size_; ++i) save_reached(base, tx, data[i]);
                } else if constexpr (std::is_class_v<CleanT>) {
                    (void)for_each_reflected_subobject_v<CleanT>(
                        [&](auto index) {
                            save_reached(base, tx, static_cast<const schema::base_t<CleanT, decltype(index)::value>&>(value));
                            return vok();
                        },
                        [&](auto index) {
                            using member = schema::member_t<CleanT, decltype(index)::value>;
                            save_reached(base, tx, member::get(value));
                            return vok();
                        });
                }
            }
            static void touch_owned(XBufferCore& core, const void* p, std::size_t bytes) noexcept {
                touch_range(core, *core.touch_log_, p, bytes);
            }
            template <typename T>
            static void touch_owned_value(XBufferCore& core, const T& value) noexcept {
                touch_range(core, *core.touch_log_, &value, sizeof(T));
                touch_reached(core, *core.touch_log_, value);
            }
            // A touch of a changed scalar at p (at most 8 bytes): x is old
            // xor new (nonzero, little endian); the bytes from the first
            // changed to the last. touch_range's checks for one to eight
            // bytes.
            XBUFFER_DETAIL_INLINE static void touch_changed(XUntypedBuffer& xbuf, const void* p, std::uint64_t x) noexcept {
                XBufferCore& core = xbuf;
                DeltaTouchLog* const log = core.touch_log_.get();
                if (log == nullptr) return;
                const unsigned lo = static_cast<unsigned>(std::countr_zero(x)) >> 3;
                const unsigned bytes = ((71u - static_cast<unsigned>(std::countl_zero(x))) >> 3) - lo;
                const char* const first = static_cast<const char*>(p) + lo;
                if (core.raw_size() >= sizeof(XBufferCore::arena_header)) [[likely]] {
                    const char* const image = core.data();
                    const std::uint64_t at = std::uint64_t(first - image);
                    const std::uint64_t used = used_of(image);
                    if (at - payload_begin < used - payload_begin && bytes <= used - at) [[likely]]
                        return log->add(static_cast<std::uint32_t>(at), bytes);
                }
                touch_range_out(core, *log, first, bytes);
            }
            XBUFFER_DETAIL_NOINLINE static void touch_range_out(XBufferCore& core, DeltaTouchLog& log, const void* p,
                                                                std::size_t bytes) noexcept {
                touch_range(core, log, p, bytes);
            }
            // value's bytes and the blocks of every string and container it reaches.
            template <typename T>
            static void touch_value(XUntypedBuffer& xbuf, const T& value) noexcept {
                XBufferCore& core = xbuf;
                DeltaTouchLog* const log = core.touch_log_.get();
                if (log == nullptr) return;
                touch_range(core, *log, &value, sizeof(T));
                touch_reached(core, *log, value);
            }
            template <typename T>
            static void touch_reached(XBufferCore& core, DeltaTouchLog& log, const T& value) noexcept {
                using CleanT = std::remove_cv_t<T>;
                if constexpr (!wire_value_needs_validation_v<CleanT>) {
                    (void)core;
                    (void)log;
                    (void)value;
                } else if constexpr (std::is_array_v<CleanT>) {
                    for (const auto& elem : value) touch_reached(core, log, elem);
                } else if constexpr (is_fixed_string_v<CleanT>) {
                    const auto& str = static_cast<const XString&>(value);
                    // The whole block, slack included (a block freed and
                    // reused may leave its old bytes zeroed in the slack).
                    if (!str.is_inline() && str.capacity_ != 0)
                        touch_range(core, log, delta_heap_data<char>(str.data_delta),
                                    XBufferCore::arena_header::block_size(str.capacity_ + 1u));
                } else if constexpr (is_fixed_flat_set_v<CleanT> || is_fixed_flat_map_v<CleanT> ||
                                     is_fixed_vector_v<CleanT>) {
                    using Elem = typename CleanT::value_type;
                    const auto& v = static_cast<const XVectorCore<Elem>&>(value);
                    if (v.capacity_ == 0) return;
                    const Elem* data = delta_heap_data<Elem>(v.data_delta);
                    touch_range(core, log, data,
                                XBufferCore::arena_header::block_size(
                                    static_cast<std::uint32_t>(std::size_t(v.capacity_) * sizeof(Elem))));
                    if constexpr (wire_value_needs_validation_v<Elem>)
                        for (std::uint32_t i = 0; i < v.size_; ++i) touch_reached(core, log, data[i]);
                } else if constexpr (std::is_class_v<CleanT>) {
                    (void)for_each_reflected_subobject_v<CleanT>(
                        [&](auto index) {
                            touch_reached(core, log, static_cast<const schema::base_t<CleanT, decltype(index)::value>&>(value));
                            return vok();
                        },
                        [&](auto index) {
                            using member = schema::member_t<CleanT, decltype(index)::value>;
                            touch_reached(core, log, member::get(value));
                            return vok();
                        });
                }
            }
            // After a delta: the baseline holds the buffer as of the log's
            // current period; later touches are newer. A touches baseline
            // pairing alone gets the short path token (mix: its root
            // type's).
            static void pair_touch_log(XBufferCore& core, XDeltaBaseline& b, std::uint64_t mix) noexcept {
                b.token_.v = 0;
                DeltaTouchLog* log = touch_log_for(core);
                if (!log) {
                    b.touch_log_ = 0;
                    return;
                }
                if (log->owner != nullptr && log->owner != &b && !log->shared) {
                    // A second baseline: from now on every touch is stamped,
                    // so each finds what was touched since its own last delta.
                    log->shared = true;
                    log->token = 0;
                    log->stamp_list();
                }
                log->owner = &b;
                log->copy = !log->shared && b.record_ == XDeltaRecord::copy && !b.payload_.empty()
                                ? reinterpret_cast<std::uintptr_t>(b.payload_.data())
                                : 0u;
                b.touch_log_ = log->id;
                b.touch_stamp_ = log->now;
                if (log->now == UINT32_MAX) {
                    log->restart(core.epoch(), new_delta_stream());  // the next delta compares everything
                    return;
                }
                ++log->now;
                log->next_period();
                // The only baseline needs no stamps beyond the list.
                if (!log->shared) log->stamps_from = UINT32_MAX;
                if (b.record_ == XDeltaRecord::touches && !log->shared && !log->lost) {
                    log->token = (log->id + log->now) | 1u;
                    b.token_.v = token_of(core, *log, mix);
                } else {
                    log->token = 0;
                }
            }

            // Writes the block frame `header` announces: fingerprint (KEY),
            // digest of src's [32, used) (DIGEST), the blocks with their bytes
            // (`totals`: their encoded size).
            static std::size_t header_size(const DeltaHeader& h) noexcept {
                std::size_t size = XDELTA_HEADER_FIXED + delta_varint_size(h.version) + delta_varint_size(h.block_count);
                if (h.flags & XDELTA_FLAG_EXTENT) size += delta_varint_size(static_cast<std::uint32_t>((h.used_bytes - payload_begin) / 8u));
                return size;
            }
            static char* put_header(char* p, const DeltaHeader& h) noexcept {
                p[0] = 'X';
                p[1] = 'D';
                p[2] = static_cast<char>((XDELTA_FORMAT_MAJOR << 4) | XDELTA_FORMAT_MINOR);
                p[3] = static_cast<char>(h.flags);
                if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) delta_store_le(p + 4, h.stream);
                else std::memcpy(p + 4, &h.stream, 8);
                p += XDELTA_HEADER_FIXED;
                p = delta_put_varint(p, h.version);
                if (h.flags & XDELTA_FLAG_EXTENT) p = delta_put_varint(p, static_cast<std::uint32_t>((h.used_bytes - payload_begin) / 8u));
                return delta_put_varint(p, h.block_count);
            }

            static vstatus write_delta_v(std::string& out, const DeltaHeader& header, std::uint64_t schema_hash,
                                         std::uint64_t root_type_id, const char* src, const DeltaBlockBuffer& blocks,
                                         DeltaBlockTotals totals) {
                const bool key = (header.flags & XDELTA_FLAG_KEY) != 0;
                const bool digest = (header.flags & XDELTA_FLAG_DIGEST) != 0;
                const std::size_t size = header_size(header) + (key ? 16u : 0u) + (digest ? 8u : 0u) + totals.encoded;
                if (size > out.max_size() - 8u)
                    XBUFFER_VFAIL_STD(std::length_error, XErrc::length_error,
                                      "save_delta<T>(): output size exceeds string limit");
                const auto emit = [&](char* p) noexcept {
                    p = put_header(p, header);
                    if (key) {
                        const std::uint64_t fingerprint[2] = {schema_hash, root_type_id};
                        if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                            delta_store_le(p, fingerprint[0]);
                            delta_store_le(p + 8, fingerprint[1]);
                        } else {
                            std::memcpy(p, fingerprint, 16);
                        }
                        p += 16;
                    }
                    if (digest) {
                        const std::uint64_t d = xxh64(src + delta_begin, header.used_bytes - delta_begin);
                        if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) delta_store_le(p, d);
                        else std::memcpy(p, &d, 8);
                        p += 8;
                    }
                    std::size_t next = 0;
                    for (const auto& blk : blocks) {
                        const std::size_t index = blk.offset / delta_block;
                        p = delta_put_varint(p, static_cast<std::uint32_t>(index - next));
                        next = index + 1;
                        if (blk.whole) {
                            *p++ = 0;
                            std::memcpy(p, src + blk.offset, delta_block);
                            p += delta_block;
                            continue;
                        }
                        const std::uint64_t sel = delta_byte_flags(blk.mask);
                        *p++ = static_cast<char>(sel);
                        // The nonzero mask bytes: the mask is a word whose bytes sel selects.
                        if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                            const std::uint64_t le_mask = byteswap64(blk.mask);  // byte k: bits 8k to 8k + 7
                            p = delta_put_masked(p, reinterpret_cast<const char*>(&le_mask), sel);
                        } else {
                        p = delta_put_masked(p, reinterpret_cast<const char*>(&blk.mask), sel);
                        }
                        p = delta_put_masked(p, src + blk.offset, blk.mask);
                    }
                };
                // The gather of the block bytes stores 8 bytes at a time: 8
                // bytes of room past the end.
#if defined(__cpp_lib_string_resize_and_overwrite) && __cpp_lib_string_resize_and_overwrite >= 202110L
                out.resize_and_overwrite(size + 8u, [&](char* p, std::size_t) noexcept {
                    emit(p);
                    return size;
                });
#else
                out.resize(size + 8u);
                emit(out.data());
                out.resize(size);
#endif
                return vok();
            }

            static vstatus key_delta_into_v(const XDeltaBaseline& b, std::string& out, XDeltaOptions options) {
                if (b.used_ == 0 || b.version_ == 0 || b.record_ != XDeltaRecord::copy)
                    XBUFFER_VFAIL(XException, XErrc::invalid_state, "XDeltaBaseline::key_delta_into(): no recorded state");
                const std::size_t used = b.payload_.size();
                DeltaBlockBuffer blocks;
                const DeltaBlockTotals totals =
                    delta_nonzero_blocks(b.payload_.data(), delta_begin, used, blocks, options.whole_blocks);
                DeltaHeader header{};
                header.flags = XDELTA_FLAG_KEY | XDELTA_FLAG_EXTENT | (options.digest ? XDELTA_FLAG_DIGEST : 0u);
                header.stream = b.stream_;
                header.version = b.version_;
                header.used_bytes = static_cast<std::uint32_t>(used);
                header.block_count = static_cast<std::uint32_t>(blocks.size());
                return write_delta_v(out, header, b.schema_hash_, b.root_type_id_, b.payload_.data(), blocks, totals);
            }

            static void key_delta_into(const XDeltaBaseline& b, std::string& out, XDeltaOptions options) {
                XBUFFER_VREQUIRE(key_delta_into_v(b, out, options));
            }

            // ---- receiver -------------------------------------------------
            struct Parsed {
                DeltaHeader header;
                const unsigned char* data;       // the delta
                const unsigned char* end;        // its end
                const unsigned char* readable_end = nullptr;  // end of the readable bytes (end, or past it)
                // Its blocks, decoded (of a run frame: the blocks its runs
                // write, with their masks, when the parse was asked for them).
                const DeltaBlockRef* blocks = nullptr;
                std::size_t block_count = 0;
                const DeltaRunRef* runs = nullptr;  // a run frame's runs
                std::size_t run_count = 0;
                std::uint64_t digest = 0;
                std::uint64_t schema_hash = 0;
                std::uint64_t root_type_id = 0;
                std::size_t undo_bytes = 0;      // old bytes the delta overwrites (its blocks', its runs'), below old_used
                bool key = false;
                bool run_frame = false;
                bool digest_present = false;
            };

            static std::string msg(const char* who, const char* what) {
                return std::string(who) + ": " + what;
            }

            // The input does not begin as a delta: what it is instead and
            // which function takes it, when that can be told.
            XBUFFER_VNORETURN XBUFFER_DETAIL_COLD static vstatus reject_not_a_delta(const unsigned char* p, std::size_t n, const char* who) {
                const bool wire = n >= 2 && p[0] == 'X' && p[1] == 'O';
                const bool shared = n >= 2 && p[0] == 'X' && p[1] == 'S';
                XBUFFER_VFAIL(XException, XErrc::bad_magic, std::string(who) + ": not an XBuffer delta (bad magic)" +
                              (n == 0   ? ": the input is empty"
                               : wire   ? ": this is a whole message, use reload or load"
                               : shared ? ": this is a shared delta, use apply_sync"
                                        : ""));
            }

            // Header and blocks or runs; nothing written to the buffer. room:
            // readable bytes past data's end. old_used: the replica's
            // used_end (0 without a verified root of T). replica: the image a
            // non-key delta patches (null: none); the lines the delta writes
            // are prefetched during the parse. The wire names T by its fingerprint; that of
            // a root type known only at run time is given in `out`.
            template <typename T>
            static vstatus parse(std::span<const std::byte> data, std::size_t room, const XDeltaCursor& cursor,
                                 std::size_t old_used, std::vector<DeltaBlockRef>& blocks,
                                 std::vector<DeltaRunRef>& runs, Parsed& out, const char* who,
                                 const char* replica = nullptr) {
                const std::uint64_t type_hash = [&] {
                    if constexpr (runtime_root_v<T>) return out.schema_hash;
                    else return wire_schema_hash<T>();
                }();
                const std::uint64_t type_id = [&] {
                    if constexpr (runtime_root_v<T>) return out.root_type_id;
                    else return wire_root_type_id<T>();
                }();
                const auto* p = reinterpret_cast<const unsigned char*>(data.data());
                out.data = p;
                const std::size_t n = data.size_bytes();
                out.end = p + n;
                out.readable_end = out.end + room;
                if (n < 2 || p[0] != 'X' || p[1] != 'D') return reject_not_a_delta(p, n, who);
                if (n < 3) XBUFFER_VFAIL(XException, XErrc::truncated, msg(who, "delta shorter than its header"));
                if ((p[2] >> 4) != XDELTA_FORMAT_MAJOR || (p[2] & 15u) != XDELTA_FORMAT_MINOR)
                    XBUFFER_VFAIL(XException, XErrc::unsupported_version,
                                  std::string(who) + ": delta format " + std::to_string(unsigned(p[2] >> 4)) + "." +
                                      std::to_string(unsigned(p[2] & 15u)) + " is not supported; this build reads 2.0");
                if (n < XDELTA_HEADER_FIXED)
                    XBUFFER_VFAIL(XException, XErrc::truncated, msg(who, "delta shorter than its header"));
                auto& h = out.header;
                h.flags = p[3];
                if ((h.flags & ~XDELTA_FLAGS_KNOWN) != 0)
                    XBUFFER_VFAIL(XException, XErrc::unsupported_flags, msg(who, "unsupported delta flags"));
                if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) h.stream = delta_load_le<std::uint64_t>(p + 4);
                else std::memcpy(&h.stream, p + 4, 8);
                out.key = (h.flags & XDELTA_FLAG_KEY) != 0;
                out.run_frame = (h.flags & XDELTA_FLAG_RUNS) != 0;
                out.digest_present = (h.flags & XDELTA_FLAG_DIGEST) != 0;
                const bool extent = (h.flags & XDELTA_FLAG_EXTENT) != 0;
                if (out.key && out.run_frame)
                    XBUFFER_VFAIL(XException, XErrc::unsupported_flags, msg(who, "key delta as a run frame"));
                const auto* q = p + XDELTA_HEADER_FIXED;
                const auto* const end = p + n;
                std::uint32_t used_words = 0;
                if (out.run_frame) {
                    if (n < XDELTA_RUN_HEADER)
                        XBUFFER_VFAIL(XException, XErrc::truncated, msg(who, "delta shorter than its header"));
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) h.version = delta_load_le<std::uint32_t>(q);
                    else std::memcpy(&h.version, q, 4);
                    q += 4;
                    if (extent && !delta_get_varint(q, end, used_words))
                        XBUFFER_VFAIL(XException, XErrc::truncated, msg(who, "delta shorter than its header"));
                } else if (!delta_get_varint(q, end, h.version) || (extent && !delta_get_varint(q, end, used_words)) ||
                           !delta_get_varint(q, end, h.block_count)) {
                    XBUFFER_VFAIL(XException, XErrc::truncated, msg(who, "delta shorter than its header"));
                }
                if (out.key && !extent)
                    XBUFFER_VFAIL(XException, XErrc::unsupported_flags, msg(who, "key delta without extent"));
                if (h.stream == 0 || h.version == 0)
                    XBUFFER_VFAIL(XException, XErrc::delta_base_mismatch, msg(who, "delta without stream or version"));
                if (out.key) {
                    if (end - q < 16) XBUFFER_VFAIL(XException, XErrc::truncated, msg(who, "delta shorter than its header"));
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                        out.schema_hash = delta_load_le<std::uint64_t>(q);
                        out.root_type_id = delta_load_le<std::uint64_t>(q + 8);
                    } else {
                        std::memcpy(&out.schema_hash, q, 8);
                        std::memcpy(&out.root_type_id, q + 8, 8);
                    }
                    q += 16;
                    if (out.root_type_id != type_id)
                        XBUFFER_VFAIL(XException, XErrc::root_type_mismatch, msg(who, "root type id mismatch"));
                    if (out.schema_hash != type_hash)
                        XBUFFER_VFAIL(XException, XErrc::schema_mismatch, msg(who, "schema hash mismatch"));
                } else {
                    if (cursor.empty())
                        XBUFFER_VFAIL(XException, XErrc::delta_base_mismatch,
                                      msg(who, "no key delta applied yet (ask for a key delta)"));
                    if (cursor.root_type_id_ != type_id)
                        XBUFFER_VFAIL(XException, XErrc::root_type_mismatch, msg(who, "root type id mismatch"));
                    if (cursor.schema_hash_ != type_hash)
                        XBUFFER_VFAIL(XException, XErrc::schema_mismatch, msg(who, "schema hash mismatch"));
                    if (h.stream != cursor.stream_ || h.version - 1u != cursor.version_)
                        XBUFFER_VFAIL(XException, XErrc::delta_base_mismatch,
                                      msg(who, "delta does not follow the state this replica holds (ask for a key delta)"));
                }
                if (out.digest_present) {
                    if (end - q < 8) XBUFFER_VFAIL(XException, XErrc::truncated, msg(who, "delta shorter than its header"));
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) out.digest = delta_load_le<std::uint64_t>(q);
                    else std::memcpy(&out.digest, q, 8);
                    q += 8;
                }
                std::uint64_t used = old_used;
                if (extent) {
                    used = payload_begin + std::uint64_t(used_words) * 8u;
                } else if (old_used == 0) {
                    XBUFFER_VFAIL(XException, XErrc::delta_base_mismatch,
                                  msg(who, "buffer holds no verified root of this type (ask for a key delta)"));
                }
                if (used > XBufferCore::MAX_PAYLOAD)
                    XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "used size mismatch"));
                // The root is the image's first block (wire 3.0).
                if (XBufferCore::root_at >= used)
                    XBUFFER_VFAIL(XException, XErrc::root_offset_out_of_bounds, msg(who, "root offset out of bounds"));
                h.used_bytes = static_cast<std::uint32_t>(used);
                const bool fetch = replica != nullptr && !out.key;
                std::size_t undo = 0;

                if (out.run_frame) {
                    // Runs: each past the previous one's end (the first past
                    // 32), nonempty, inside [32, used). runs and blocks are
                    // kept storage; rn and bn count this delta's.
                    std::size_t rn = 0;
                    XBUFFER_TRY {
                        DeltaRunRef* rr = runs.data();
                        std::size_t rcap = runs.size();
                        std::uint64_t at = delta_begin;
                        while (q != end) {
                            std::uint32_t gap = 0, bytes = 0;
                            if (!delta_get_varint(q, end, gap) || !delta_get_varint(q, end, bytes))
                                XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "delta run truncated"));
                            at += gap;
                            if (bytes == 0 || at + bytes > used)
                                XBUFFER_VFAIL(XException, XErrc::invalid_extent_table, msg(who, "delta run out of bounds"));
                            if (std::size_t(end - q) < bytes)
                                XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "delta run truncated"));
                            if (rn == rcap) [[unlikely]] rr = delta_scratch_grow(runs, rcap);
                            rr[rn++] = {static_cast<std::uint32_t>(at), bytes, static_cast<std::uint32_t>(q - p)};
                            undo += bytes;
                            if (fetch) XBUFFER_DETAIL_PREFETCH_WITH_MSVC(replica + at, 1);
                            q += bytes;
                            at += bytes;
                        }
                    } XBUFFER_CATCH(const std::bad_alloc&) {
                        XBUFFER_VFAIL_BAD_ALLOC();
                    }
                    // The undo copy keeps the bytes below old_used (the runs
                    // past it come last).
                    const DeltaRunRef* const rr = runs.data();
                    for (std::size_t k = rn; k-- > 0 && rr[k].offset + rr[k].bytes > old_used;)
                        undo -= rr[k].offset + rr[k].bytes - std::max<std::size_t>(rr[k].offset, old_used);
                    h.block_count = static_cast<std::uint32_t>(rn);
                    out.runs = rr;
                    out.run_count = rn;
                    out.undo_bytes = undo;
                    return vok();
                }

                // Blocks: ascending; a mask byte that is present is nonzero; every
                // byte written lies inside [32, used). Each takes at least 3 bytes.
                if (h.block_count > std::size_t(end - q) / 3u)
                    XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "delta block table truncated"));
                XBUFFER_TRY {
                    if (blocks.size() < h.block_count) blocks.resize(h.block_count);
                } XBUFFER_CATCH(const std::bad_alloc&) {
                    XBUFFER_VFAIL_BAD_ALLOC();
                }
                DeltaBlockRef* refs = blocks.data();
                std::uint64_t next = 0;
                // Mask bytes are expanded with one shuffle where 8 bytes are
                // readable (before the end of the input, or in its room).
                const bool shuffle = delta_shuffle_supported();
                const auto* const readable = out.readable_end;
                for (std::uint32_t k = 0; k < h.block_count; ++k) {
                    std::uint32_t skip = 0;
                    if (!delta_get_varint(q, end, skip) || q == end)
                        XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "delta block table truncated"));
                    const std::uint64_t index = next + skip;
                    const std::uint64_t start = index * delta_block;
                    if (start >= used)
                        XBUFFER_VFAIL(XException, XErrc::invalid_extent_table, msg(who, "delta block out of bounds"));
                    const unsigned sel = *q++;
                    // Block 0 starts in the image header, whose first 32
                    // bytes no delta writes.
                    if (start == 0 && sel == 0)
                        XBUFFER_VFAIL(XException, XErrc::invalid_extent_table, msg(who, "delta block writes the header"));
                    std::uint64_t mask = ~std::uint64_t(0);
                    std::size_t bytes = delta_block;
                    if (sel == 0) {
                        if (start + delta_block > used)
                            XBUFFER_VFAIL(XException, XErrc::invalid_extent_table, msg(who, "delta block out of bounds"));
                    } else {
                        const std::size_t present = delta_shuffle.count[sel];
                        if (std::size_t(end - q) < present)
                            XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "delta block table truncated"));
                        bool nonzero = true;
                        if (shuffle && readable - q >= 8) {
                            nonzero = delta_expand_mask_shuffle(q, sel, mask, bytes);
                            q += present;
                        } else {
                            mask = 0;
                            bytes = 0;
                            for (unsigned s = sel; s != 0; s &= s - 1) {
                                const unsigned byte = *q++;
                                nonzero &= byte != 0;
                                bytes += delta_shuffle.count[byte];
                                mask |= std::uint64_t(byte) << (8 * std::countr_zero(s));
                            }
                        }
                        if (!nonzero)
                            XBUFFER_VFAIL(XException, XErrc::invalid_extent_table, msg(who, "delta block mask byte is zero"));
                        if (start + 63u - unsigned(std::countl_zero(mask)) >= used)
                            XBUFFER_VFAIL(XException, XErrc::invalid_extent_table, msg(who, "delta block out of bounds"));
                        if (start == 0 && unsigned(std::countr_zero(mask)) < delta_begin)
                            XBUFFER_VFAIL(XException, XErrc::invalid_extent_table, msg(who, "delta block writes the header"));
                    }
                    if (std::size_t(end - q) < bytes)
                        XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "delta block table truncated"));
                    refs[k] = {static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(q - p), mask};
                    if (fetch) {
                        XBUFFER_DETAIL_PREFETCH_WITH_MSVC(replica + start, 1);
                    }
                    q += bytes;
                    const std::size_t lo = std::max<std::size_t>(std::size_t(start), delta_begin);
                    if (lo < old_used) undo += std::min<std::size_t>(std::size_t(start) + delta_block, old_used) - lo;
                    next = index + 1;
                }
                out.blocks = refs;
                out.block_count = h.block_count;
                out.undo_bytes = undo;
                if (q != end) XBUFFER_VFAIL(XException, XErrc::size_mismatch, msg(who, "delta length mismatch"));
                return vok();
            }

            // A run's bytes `mask` of block i into the blocks (ascending).
            template <typename BlockFn>
            static void for_each_block(const Parsed& parsed, BlockFn&& fn) {
                for (std::size_t k = 0; k < parsed.block_count; ++k) {
                    const DeltaBlockRef& r = parsed.blocks[k];
                    fn(std::size_t(r.offset), reinterpret_cast<const char*>(parsed.data + r.src), r.mask);
                }
            }
            // Writes the delta's bytes into the image at base.
            static void patch(char* base, const Parsed& parsed) noexcept {
                if (parsed.run_frame) {
                    for (std::size_t k = 0; k < parsed.run_count; ++k) {
                        const DeltaRunRef& r = parsed.runs[k];
                        copy_run(base + r.offset, reinterpret_cast<const char*>(parsed.data + r.src), r.bytes);
                    }
                    return;
                }
                const char* const src_end = reinterpret_cast<const char*>(parsed.readable_end);
                for_each_block(parsed, [&](std::size_t offset, const char* bytes, std::uint64_t mask) {
                    delta_get_masked(base + offset, bytes, mask, src_end);
                });
            }
            // patch, first saving the bytes it overwrites below old_used
            // (parsed.undo_bytes of them) at undo.
            static void patch_saving(char* base, const Parsed& parsed, std::size_t old_used, char* undo) noexcept {
                if (parsed.run_frame) {
                    for (std::size_t k = 0; k < parsed.run_count; ++k) {
                        const DeltaRunRef& r = parsed.runs[k];
                        if (r.offset < old_used) {
                            const std::size_t kept = std::min<std::size_t>(std::size_t(r.offset) + r.bytes, old_used) - r.offset;
                            std::memcpy(undo, base + r.offset, kept);
                            undo += kept;
                        }
                        copy_run(base + r.offset, reinterpret_cast<const char*>(parsed.data + r.src), r.bytes);
                    }
                    return;
                }
                const char* const src_end = reinterpret_cast<const char*>(parsed.readable_end);
                for_each_block(parsed, [&](std::size_t offset, const char* bytes, std::uint64_t mask) {
                    const std::size_t lo = std::max(offset, delta_begin);  // block 0: from 32
                    if (lo < old_used) {
                        const std::size_t kept = std::min(offset + delta_block, old_used) - lo;
                        if (kept == delta_block) std::memcpy(undo, base + offset, delta_block);
                        else std::memcpy(undo, base + lo, kept);
                        undo += kept;
                    }
                    delta_get_masked(base + offset, bytes, mask, src_end);
                });
            }
            // A buffer that also sends deltas gets the bytes a delta wrote as
            // touches (log current before the delta's epoch).
            static void touch_written(DeltaTouchLog& log, const Parsed& parsed) noexcept {
                if (parsed.run_frame) {
                    for (std::size_t k = 0; k < parsed.run_count; ++k) log.add(parsed.runs[k].offset, parsed.runs[k].bytes);
                    return;
                }
                for_each_block(parsed, [&](std::size_t offset, const char*, std::uint64_t mask) {
                    const auto lo = static_cast<std::uint32_t>(std::countr_zero(mask));
                    const auto hi = 64u - static_cast<std::uint32_t>(std::countl_zero(mask));
                    log.add(static_cast<std::uint32_t>(offset) + lo, hi - lo);
                });
            }

            template <typename T>
            static vstatus check_digest(const XBufferCore& core, const Parsed& parsed, const char* who) {
                if (!parsed.digest_present) return vok();
                const char* base = static_cast<const char*>(core.get_address());
                const std::size_t used = parsed.header.used_bytes;
                if (xxh64(base + delta_begin, used - delta_begin) != parsed.digest)
                    XBUFFER_VFAIL(XException, XErrc::digest_mismatch,
                                  msg(who, "result differs from the sender's digest (ask for a key delta)"));
                return vok();
            }

#if XBUFFER_DETAIL_DELTA_WIRE_PATH
            // ---- big-endian host (portable_codec, contrib/portable) -----------
            // A delta is of the little-endian image. The sender computes it
            // from a converted copy; the receiver converts its image, applies
            // the delta, and converts back, then verifies the result whole.
            static vstatus codec_status(const XStatus& status, const char* who) {
                if (!status) XBUFFER_VFAIL(XException, status.code(), std::string(who) + ": " + status.error().message);
                return vok();
            }
            static std::span<std::byte> image_span(char* base, std::size_t used) noexcept {
                return std::span<std::byte>(reinterpret_cast<std::byte*>(base), used);
            }
            // dst = image [0, used), little-endian.
            template <typename T>
            static vstatus wire_copy_of(DeltaCopy& dst, const char* image, std::size_t used, const char* who) {
                dst.clear();
                dst.resize(used);
                std::memcpy(dst.data(), image, used);
                return codec_status(portable_codec<T>::to_wire(image_span(dst.data(), used)), who);
            }
            // Image [0, used) whose header's first 32 bytes are in host order
            // and the rest little-endian (a key delta applied): host order.
            template <typename T>
            static vstatus key_image_to_host(char* base, std::size_t used, const char* who) {
                for (std::size_t at = 0; at < 24; at += 8) {
                    std::uint64_t v;
                    std::memcpy(&v, base + at, 8);
                    delta_store_le(base + at, v);
                }
                for (std::size_t at = 24; at < 32; at += 4) {
                    std::uint32_t v;
                    std::memcpy(&v, base + at, 4);
                    delta_store_le(base + at, v);
                }
                return codec_status(portable_codec<T>::to_host(image_span(base, used)), who);
            }
            // The image before a failed delta: [0, old_used) from the copy,
            // the bytes the delta wrote past it zero again.
            static void restore_image(XBufferCore& core, const char* saved, std::size_t old_used,
                                      std::size_t used) noexcept {
                char* const base = core.data();
                std::memcpy(base, saved, old_used);
                if (used > old_used) std::memset(base + old_used, 0, used - old_used);
            }
            // A non-key delta on a big-endian replica: all or nothing (the
            // image is copied first). Verified: the whole verification
            // (last_check full); Admit: the checks of
            // apply_incremental, plus the conversion's own.
            template <typename T, bool Admit>
            static vstatus apply_incremental_be(XUntypedBuffer& xbuf, const Parsed& parsed, XDeltaCursor& cursor,
                                                const char* who) {
                XBufferCore& core = xbuf;
                const std::size_t used = parsed.header.used_bytes;
                const std::size_t old_used = static_cast<std::size_t>(core.arena()->used_end);
                DeltaTouchLog* const relay = relay_log(core);
                if constexpr (Admit) {
                    using Storage = std::conditional_t<has_wire_allocator_ctor<T>, T, ReflectRoot<T>>;
                    if (sizeof(Storage) > used - XBufferCore::root_at || XBufferCore::root_at % alignof(Storage) != 0)
                        XBUFFER_VFAIL(XException, XErrc::root_mismatch, msg(who, "root not found"));
                }
                DeltaCopy& saved = cursor.saved_image_;
                XBUFFER_TRY {
                    saved.clear();
                    saved.resize(old_used);
                } XBUFFER_CATCH(const std::bad_alloc&) {
                    XBUFFER_VFAIL_BAD_ALLOC();
                }
                if (used > core.raw_size() && !core.grow(used - core.raw_size()))
                    XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, arena_failure_message);
                char* const base = core.data();
                std::memcpy(saved.data(), base, old_used);
                XBUFFER_ROLLBACK_BEGIN
                    XBUFFER_VTRY(codec_status(portable_codec<T>::to_wire(image_span(base, old_used)), who));
                    // Bytes at or past old_used are zero (zero tail).
                    patch(base, parsed);
                    if (used < old_used) std::memset(base + used, 0, old_used - used);
                    delta_store_le(base + offsetof(XBufferCore::arena_header, used_end), static_cast<std::uint32_t>(used));
                    XBUFFER_VTRY(check_digest<T>(core, parsed, who));
                    XBUFFER_VTRY(codec_status(portable_codec<T>::to_host(image_span(base, used)), who));
                    if constexpr (!Admit) {
                        const T* root_ptr = find_root<T>(core);
                        if (!root_ptr) XBUFFER_VFAIL(XException, XErrc::root_mismatch, msg(who, "root not found"));
                        XBUFFER_VTRY(verify_loaded_image(*root_ptr, core, default_wire_upstream(),
                                                         &xbuf.retained_reload_scratch(), who));
                    }
                XBUFFER_ROLLBACK_END(restore_image(core, saved.data(), old_used, used))

                // Committed, as apply_incremental commits.
                if constexpr (!Admit) core.take_loaded_free_state();
                core.advance_epoch();
                core.note_delta_applied();
                if (relay) {
                    touch_written(*relay, parsed);
                    relay->epoch = core.epoch();
                }
                cursor.version_ = parsed.header.version;
                cursor.last_check_ = Admit ? XDeltaCheck::admit : XDeltaCheck::full;
                return vok();
            }
#endif

            // The touch log of a buffer that also sends deltas, when it
            // describes the content: a delta's written bytes become touches.
            static DeltaTouchLog* relay_log(XBufferCore& core) noexcept {
                DeltaTouchLog* const log = core.touch_log_.get();
                return log && log->epoch == core.epoch() ? log : nullptr;
            }

            // Admit: the key delta's payload is taken as XReceiver::reload<T,
            // admit> takes a wire (root inside the used payload), no
            // checked-byte map is built, and its free blocks are the sender's,
            // checked only by the whole verification.
            template <typename T, bool Admit = false>
            static vstatus apply_key(XUntypedBuffer& xbuf, const Parsed& parsed, XDeltaCursor& cursor, const char* who) {
                XBufferCore& core = xbuf;
                const std::size_t used = parsed.header.used_bytes;
                if (core.scope_refuses(used))
                    XBUFFER_VFAIL(XException, XErrc::borrowed, XBufferCore::scope_refused_message);
                cursor.clear();
                XBUFFER_ROLLBACK_BEGIN
                    std::size_t clean_from = 0;
                    XBUFFER_VTRY(core.reinit_for_overwrite(used, clean_from));
                    char* base = core.data();
                    // The header first: the delta writes from byte 32 on.
                    if constexpr (runtime_root_v<T>)
                        XBufferCore::write_image_header(base, used, runtime_schema_hash(core), runtime_root_type_id(core));
                    else
                        XBufferCore::write_image_header(base, used, wire_schema_hash<T>(), wire_root_type_id<T>());
                    // Bytes a key delta leaves out are zero: from
                    // clean_from on already; below, each byte written once
                    // (blocks' words with their zeros, gaps zeroed).
                    const std::size_t stale_end = std::min(clean_from, used);
                    std::size_t written = delta_begin;
                    const char* const src_end = reinterpret_cast<const char*>(parsed.readable_end);
                    for_each_block(parsed, [&](std::size_t offset, const char* bytes, std::uint64_t mask) {
                        if (written < std::min(offset, stale_end))
                            std::memset(base + written, 0, std::min(offset, stale_end) - written);
                        const std::size_t words = std::min<std::size_t>(delta_block, used - offset) / 8u;
                        // Block 0 starts in the image header: its words from delta_begin.
                        const std::size_t skip = offset < delta_begin ? delta_begin - offset : 0u;
                        delta_set_masked(base + offset + skip, bytes, mask >> skip, words - skip / 8u, src_end);
                        written = offset + 8 * words;
                    });
                    if (written < stale_end) std::memset(base + written, 0, stale_end - written);
                    XBUFFER_VTRY(check_digest<T>(core, parsed, who));
#if XBUFFER_DETAIL_BIG_ENDIAN
                    XBUFFER_VTRY(key_image_to_host<T>(base, used, who));
#elif defined(XBUFFER_TEST_DELTA_WIRE_PATH)
                    if (test_wire_path()) {
                        XBUFFER_VTRY(key_image_to_host<T>(base, used, who));
                    }
#endif
                    core.take_loaded_free_state();
                    if constexpr (Admit) {
                        XBUFFER_VTRY(xbuf.template finish_admitted_load<T>(used, who));
                    } else {
                        XBUFFER_VTRY(xbuf.template finish_verified_load<T>(used, default_wire_upstream(), who,
                                                                           &xbuf.retained_reload_scratch()));
                    }
                XBUFFER_ROLLBACK_END(core.reset_arena(0))
                core.note_delta_applied();
                cursor.stream_ = parsed.header.stream;
                cursor.version_ = parsed.header.version;
                if constexpr (runtime_root_v<T>) {
                    cursor.schema_hash_ = runtime_schema_hash(core);
                    cursor.root_type_id_ = runtime_root_type_id(core);
                } else {
                    cursor.schema_hash_ = wire_schema_hash<T>();
                    cursor.root_type_id_ = wire_root_type_id<T>();
                }
                cursor.last_check_ = Admit ? XDeltaCheck::admit : XDeltaCheck::key;
                return vok();
            }

            // Restores what an incremental delta changed (its bytes, used_end)
            // from the undo copy patch_saving made.
            static void roll_back(XBufferCore& core, const Parsed& parsed, const char* undo, std::size_t old_used) noexcept {
                char* base = core.data();
                const std::size_t used = parsed.header.used_bytes;
                // Bytes at or past old_used were zero (zero tail); the delta
                // wrote only below used.
                if (parsed.run_frame) {
                    for (std::size_t k = 0; k < parsed.run_count; ++k) {
                        const std::size_t offset = parsed.runs[k].offset, end = offset + parsed.runs[k].bytes;
                        if (offset < old_used) {
                            const std::size_t kept = std::min(end, old_used) - offset;
                            std::memcpy(base + offset, undo, kept);
                            undo += kept;
                        }
                        const std::size_t from = std::max(offset, old_used);
                        if (end > from) std::memset(base + from, 0, end - from);
                    }
                } else {
                    for_each_block(parsed, [&](std::size_t offset, const char*, std::uint64_t) {
                        const std::size_t lo = std::max(offset, delta_begin);  // block 0: from 32
                        if (lo < old_used) {
                            const std::size_t kept = std::min(offset + delta_block, old_used) - lo;
                            std::memcpy(base + lo, undo, kept);
                            undo += kept;
                        }
                        const std::size_t from = std::max(offset, old_used);
                        const std::size_t to = std::min(offset + delta_block, used);
                        if (to > from) std::memset(base + from, 0, to - from);
                    });
                }
                if (used < old_used) std::memcpy(base + used, undo, old_used - used);
                core.arena()->used_end = static_cast<std::uint32_t>(old_used);
            }

            // A non-key delta: patched in place, then what the tier asks for. Admit: the
            // parse's checks and the root inside the used payload. Full: the whole
            // payload verified as by reload_verified(). An undo copy where a check can
            // still refuse the patched bytes.
            template <typename T, bool Admit>
            static vstatus apply_incremental(XUntypedBuffer& xbuf, const Parsed& parsed, XDeltaCursor& cursor,
                                             DeltaReceiveScratch& scratch, const char* who) {
                XBufferCore& core = xbuf;
                const std::size_t used = parsed.header.used_bytes;
                const std::size_t old_used = static_cast<std::size_t>(core.arena()->used_end);
                DeltaTouchLog* const relay = relay_log(core);
                if constexpr (Admit)
                    if (root_bytes_of<T>(core) > used - XBufferCore::root_at ||
                        XBufferCore::root_at % alignof(root_storage_t<T>) != 0)
                        XBUFFER_VFAIL(XException, XErrc::root_mismatch, msg(who, "root not found"));

                auto& undo = scratch.undo;
                const bool keep_undo = !Admit || parsed.digest_present;
                if (keep_undo) {
                    const std::size_t undo_bytes = parsed.undo_bytes + (used < old_used ? old_used - used : 0u);
                    XBUFFER_TRY {
                        if (undo.size() < undo_bytes) undo.resize(undo_bytes);
                    } XBUFFER_CATCH(const std::bad_alloc&) {
                        XBUFFER_VFAIL_BAD_ALLOC();
                    }
                }
                if (used > core.raw_size() && !core.grow(used - core.raw_size()))
                    XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, arena_failure_message);

                // Bytes at or past old_used are zero (zero tail).
                char* base = core.data();
                if (keep_undo) {
                    patch_saving(base, parsed, old_used, undo.data());
                    if (used < old_used) std::memcpy(undo.data() + parsed.undo_bytes, base + used, old_used - used);
                } else {
                    patch(base, parsed);
                }
                if (used < old_used) std::memset(base + used, 0, old_used - used);
                core.arena()->used_end = static_cast<std::uint32_t>(used);
                if (keep_undo) {
                    XBUFFER_ROLLBACK_BEGIN
                        XBUFFER_VTRY(check_digest<T>(core, parsed, who));
                        if constexpr (!Admit) {
                            const T* root_ptr = find_root<T>(core);
                            if (!root_ptr) XBUFFER_VFAIL(XException, XErrc::root_mismatch, msg(who, "root not found"));
                            XBUFFER_VTRY(verify_loaded_image(*root_ptr, core, default_wire_upstream(),
                                                             &xbuf.retained_reload_scratch(), who));
                        }
                    XBUFFER_ROLLBACK_END(roll_back(core, parsed, undo.data(), old_used))
                }

                // Committed.
                if constexpr (!Admit) core.take_loaded_free_state();
                core.advance_epoch();
                core.note_delta_applied();
                if (relay) {
                    touch_written(*relay, parsed);
                    relay->epoch = core.epoch();
                }
                cursor.version_ = parsed.header.version;
                cursor.last_check_ = Admit ? XDeltaCheck::admit : XDeltaCheck::full;
                return vok();
            }

            // Whether the buffer holds an admitted root of T that this
            // version of the cursor's stream patches (the short paths keep
            // the used size, so the root stays). A version past 1 following
            // the cursor's means the cursor holds a key delta.
            template <typename T>
            static XBUFFER_DETAIL_INLINE bool small_base_ok(const XBufferCore& core, const XDeltaCursor& cursor,
                                                            std::uint64_t stream, std::uint32_t version) noexcept {
                static_assert(XBufferCore::root_at % alignof(root_storage_t<T>) == 0);
                if (version - 1u != cursor.version_ || version < 2u || stream != cursor.stream_ ||
                    cursor.root_type_id_ != root_type_id_of<T>(core) || cursor.schema_hash_ != root_schema_hash<T>(core) ||
                    !core.template root_is<T>())
                    return false;
                const auto* const sm = core.arena();
                if (sm == nullptr) return false;
                const std::size_t used = static_cast<std::size_t>(sm->used_end);
                return used <= core.raw_size() && used >= XBufferCore::root_at + root_bytes_of<T>(core);
            }
            // A short path's end after the bytes are written: new epoch (root
            // and key stay), bytes as touches of a relay, cursor at
            // `version`.
            template <typename Touches>
            static XBUFFER_DETAIL_INLINE void finish_small(XBufferCore& core, XDeltaCursor& cursor, std::uint32_t version,
                                                           DeltaTouchLog* relay, Touches&& touches) noexcept {
                core.advance_epoch();
                core.note_delta_applied();
                if (relay) [[unlikely]] {
                    touches(*relay);
                    relay->epoch = core.epoch();
                }
                cursor.version_ = version;
                cursor.last_check_ = XDeltaCheck::admit;
            }

            // Trust tier admit: a block frame with no flags and at most
            // delta_small_blocks blocks to a buffer holding a root of T, read
            // in place in one pass (no padded copy or block table) with the
            // checks of parse and apply_incremental, then applied as
            // that applies it. False, nothing changed, for any other delta or
            // a failed check: the general path decides.
            template <typename T>
            static bool apply_small(XUntypedBuffer& xbuf, std::span<const std::byte> data, XDeltaCursor& cursor) {
                XBufferCore& core = xbuf;
                const auto* const p = reinterpret_cast<const unsigned char*>(data.data());
                const auto* const end = p + data.size();
                // Header: magic, format, no flags (one word), the stream and
                // the next version of the cursor's; the used size stays.
                constexpr std::uint32_t head = run_frame_word(0);
                std::uint32_t word;
                std::uint64_t stream;
                if (data.size() < XDELTA_HEADER_FIXED + 2u) return false;
                std::memcpy(&word, p, 4);
                std::memcpy(&stream, p + 4, 8);
                if (word != head) return false;
                const auto* q = p + XDELTA_HEADER_FIXED;
                std::uint32_t version = 0, count = 0;
                if (!delta_get_varint_short(q, end, version) || !delta_get_varint_short(q, end, count) ||
                    count > delta_small_blocks || !small_base_ok<T>(core, cursor, stream, version))
                    return false;
                const std::size_t used = static_cast<std::size_t>(core.arena()->used_end);
                // Blocks (parse): ascending, a mask byte that is present is
                // nonzero, every byte written inside [32, used).
                XBUFFER_INDETERMINATE DeltaBlockRef refs[delta_small_blocks];
                XBUFFER_INDETERMINATE unsigned char sels[delta_small_blocks];
                std::uint64_t next = 0;
                for (std::uint32_t k = 0; k < count; ++k) {
                    std::uint32_t skip = 0;
                    if (!delta_get_varint_short(q, end, skip) || q == end) return false;
                    const std::uint64_t index = next + skip;
                    const std::uint64_t start = index * delta_block;
                    const unsigned sel = *q++;
                    std::uint64_t mask = ~std::uint64_t(0);
                    std::size_t bytes = delta_block;
                    if (sel == 0) {
                        if (start == 0 || start + delta_block > used) return false;
                    } else {
                        if (start >= used || std::size_t(end - q) < delta_shuffle.count[sel]) return false;
                        mask = 0;
                        bytes = 0;
                        for (unsigned s = sel; s != 0; s &= s - 1) {
                            const unsigned byte = *q++;
                            if (byte == 0) return false;
                            bytes += delta_shuffle.count[byte];
                            mask |= std::uint64_t(byte) << (8 * std::countr_zero(s));
                        }
                        if (start + 63u - unsigned(std::countl_zero(mask)) >= used ||
                            (start == 0 && unsigned(std::countr_zero(mask)) < delta_begin))
                            return false;
                    }
                    if (std::size_t(end - q) < bytes) return false;
                    refs[k] = {static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(q - p), mask};
                    sels[k] = static_cast<unsigned char>(sel);
                    q += bytes;
                    next = index + 1;
                }
                if (q != end) return false;

                // Applied (apply_incremental without an undo copy).
                DeltaTouchLog* const relay = relay_log(core);
                char* const base = core.data();
                for (std::uint32_t k = 0; k < count; ++k) {
                    char* const blk = base + refs[k].offset;
                    const char* src = reinterpret_cast<const char*>(p + refs[k].src);
                    const std::uint64_t mask = refs[k].mask;
                    if (mask == ~std::uint64_t(0)) {
                        std::memcpy(blk, src, delta_block);
                        continue;
                    }
                    // delta_get_masked_plain, by the selector.
                    for (unsigned s = sels[k]; s != 0; s &= s - 1) {
                        const unsigned w = static_cast<unsigned>(std::countr_zero(s));
                        const unsigned bits = static_cast<unsigned>(mask >> (8 * w)) & 0xFFu;
                        char* const to = blk + 8 * w;
                        if (bits == 0xFFu) {
                            std::memcpy(to, src, 8);
                            src += 8;
                        } else {
                            for (unsigned bit = bits; bit != 0; bit &= bit - 1) to[std::countr_zero(bit)] = *src++;
                        }
                    }
                }
                finish_small(core, cursor, version, relay, [&](DeltaTouchLog& log) {
                    for (std::uint32_t k = 0; k < count; ++k) {
                        const auto lo = static_cast<std::uint32_t>(std::countr_zero(refs[k].mask));
                        const auto hi = 64u - static_cast<std::uint32_t>(std::countl_zero(refs[k].mask));
                        log.add(refs[k].offset + lo, hi - lo);
                    }
                });
                return true;
            }

            // Trust tier admit: a run frame with no other flag and at most
            // delta_small_runs runs, likewise (one run here, more in
            // apply_runs_list). False, nothing changed, otherwise.
            template <typename T>
            static XBUFFER_DETAIL_INLINE bool apply_runs_small(XUntypedBuffer& xbuf, std::span<const std::byte> data,
                                                               XDeltaCursor& cursor) {
                XBufferCore& core = xbuf;
                const auto* const p = reinterpret_cast<const unsigned char*>(data.data());
                const auto* const end = p + data.size();
                // Header: magic, format and run flag (one word), stream, the
                // cursor's next version; used size unchanged. Then at least one
                // run.
                std::uint32_t word, version;
                std::uint64_t stream;
                if (data.size() < XDELTA_RUN_HEADER + 3u) return false;
                std::memcpy(&word, p, 4);
                std::memcpy(&stream, p + 4, 8);
                std::memcpy(&version, p + 12, 4);
                if (word != run_frame_word(XDELTA_FLAG_RUNS) || !small_base_ok<T>(core, cursor, stream, version))
                    return false;
                const std::size_t used = static_cast<std::size_t>(core.arena()->used_end);
                // The first run (parse): past 32, nonempty, inside [32, used).
                const auto* q = p + XDELTA_RUN_HEADER;
                std::uint32_t gap = 0, bytes = 0;
                if (!delta_get_varint_short(q, end, gap) || !delta_get_varint_short(q, end, bytes)) return false;
                const std::uint64_t at = delta_begin + std::uint64_t(gap);
                if (bytes == 0 || at + bytes > used || std::size_t(end - q) < bytes) return false;
                if (q + bytes != end) return apply_runs_list<T>(xbuf, p, end, cursor, version);
                DeltaTouchLog* const relay = relay_log(core);
                copy_run(core.data() + at, reinterpret_cast<const char*>(q), bytes);
                finish_small(core, cursor, version, relay,
                                [&](DeltaTouchLog& log) { log.add(static_cast<std::uint32_t>(at), bytes); });
                return true;
            }
            // apply_runs_small for more than one run (the header checked).
            template <typename T>
            XBUFFER_DETAIL_NOINLINE static bool apply_runs_list(XUntypedBuffer& xbuf, const unsigned char* p,
                                                                const unsigned char* end, XDeltaCursor& cursor,
                                                                std::uint32_t version) {
                XBufferCore& core = xbuf;
                const std::size_t used = static_cast<std::size_t>(core.arena()->used_end);
                // Runs (parse): each past the end of the one before (the first
                // past 32), nonempty, inside [32, used).
                XBUFFER_INDETERMINATE DeltaRunRef refs[delta_small_runs];
                std::uint32_t count = 0;
                std::uint64_t at = delta_begin;
                for (const auto* q = p + XDELTA_RUN_HEADER; q != end;) {
                    std::uint32_t gap = 0, bytes = 0;
                    if (count == delta_small_runs || !delta_get_varint_short(q, end, gap) ||
                        !delta_get_varint_short(q, end, bytes))
                        return false;
                    at += gap;
                    if (bytes == 0 || at + bytes > used || std::size_t(end - q) < bytes) return false;
                    refs[count++] = {static_cast<std::uint32_t>(at), bytes, static_cast<std::uint32_t>(q - p)};
                    q += bytes;
                    at += bytes;
                }
                DeltaTouchLog* const relay = relay_log(core);
                char* const base = core.data();
                for (std::uint32_t k = 0; k < count; ++k)
                    copy_run(base + refs[k].offset, reinterpret_cast<const char*>(p + refs[k].src), refs[k].bytes);
                finish_small(core, cursor, version, relay, [&](DeltaTouchLog& log) {
                    for (std::uint32_t k = 0; k < count; ++k) log.add(refs[k].offset, refs[k].bytes);
                });
                return true;
            }

            // Admit: trust tier admit (apply_incremental, apply_key<T,
            // true>); false: apply_delta_verified<T>. `fresh`: an XReceiver's
            // capacity, for a key delta into a buffer without storage.
            template <typename T, bool Admit = false, typename... Fresh>
            static vstatus apply(XUntypedBuffer& xbuf, std::span<const std::byte> data, XDeltaCursor& cursor,
                                 const Fresh&... fresh) {
                static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(),
                              "apply_delta_verified<T>() requires an admitted fixed-schema wire type.");
                if constexpr (Admit && !XBUFFER_DETAIL_BIG_ENDIAN) {
#if defined(XBUFFER_TEST_DELTA_WIRE_PATH)
                    if (!test_wire_path())
#endif
                    if (data.size() >= 4u) {
                        const auto flags = std::to_integer<unsigned>(data[3]);
                        if (flags == XDELTA_FLAG_RUNS ? apply_runs_small<T>(xbuf, data, cursor)
                                                      : flags == 0 && apply_small<T>(xbuf, data, cursor))
                            return vok();
                    }
                }
                return apply_general<T, Admit>(xbuf, data, cursor, fresh...);
            }
            // An XReceiver's apply: a buffer that has storage keeps its own
            // limit; one without storage takes apply_into_empty.
            template <typename T, bool Admit>
            XBUFFER_DETAIL_NOINLINE static vstatus apply_general(XUntypedBuffer& xbuf, std::span<const std::byte> data,
                                                                 XDeltaCursor& cursor,
                                                                 const XUntypedBuffer::MaximumCapacity& fresh) {
                if (static_cast<XBufferCore&>(xbuf).data() == nullptr) [[unlikely]]
                    return apply_into_empty<T, Admit>(xbuf, data, cursor, fresh);
                return apply_general<T, Admit>(xbuf, data, cursor);
            }
            // A receiver's delta into a buffer without storage: storage with
            // the receiver's MaximumCapacity, then the usual path (a key delta
            // above the limit: capacity_exceeded before any write). On failure
            // the buffer is as before.
            template <typename T, bool Admit>
            XBUFFER_DETAIL_COLD static vstatus apply_into_empty(XUntypedBuffer& xbuf, std::span<const std::byte> data,
                                                                XDeltaCursor& cursor,
                                                                const XUntypedBuffer::MaximumCapacity& fresh) {
                XBufferCore& core = xbuf;
                const XGrowPolicy own = core.growth_policy();
                receive_scratch(cursor).refused_used = 0;  // (as apply_general starts)
                XBUFFER_ROLLBACK_BEGIN
                    XBUFFER_VTRY(core.create_receiver_storage(XWIRE_PAYLOAD_BEGIN, fresh));
                    XBUFFER_VTRY(apply_general<T, Admit>(xbuf, data, cursor));
                XBUFFER_ROLLBACK_END(core.drop_receiver_storage(own))
                return vok();
            }
            template <typename T, bool Admit>
            XBUFFER_DETAIL_NOINLINE static vstatus apply_general(XUntypedBuffer& xbuf, std::span<const std::byte> data,
                                                                 XDeltaCursor& cursor) {
                constexpr const char* who = Admit ? "XReceiver::apply_delta<T, admit>()" : "apply_delta_verified<T>()";
                XBufferCore& core = xbuf;
                // The cursor's fields are read throughout: fetched while the
                // buffer's state is looked up.
                XBUFFER_DETAIL_PREFETCH_WITH_MSVC(&cursor, 1);
                // A non-key delta patches a verified root of T that this
                // cursor's key delta produced.
                const bool has_state = core.template root_is<T>() && core.arena() != nullptr;
                const std::size_t old_used = has_state ? static_cast<std::size_t>(core.arena()->used_end) : 0u;
                // A small delta is read from a copy with room past its end, so
                // that every block's bytes are scattered a word at a time.
                DeltaReceiveScratch& scratch = receive_scratch(cursor);
                // A refusal for the maximum names this call's delta (the
                // caller's bytes); none is left from an earlier call.
                const std::byte* const given = data.data();
                scratch.refused_used = 0;
                std::size_t room = 0;
                if (data.size() <= delta_padded_max) {
                    XBUFFER_TRY {
                        auto& input = scratch.input;
                        if (input.size() < data.size() + delta_padding) input.resize(delta_padded_max + delta_padding);
                        if (!data.empty()) std::memcpy(input.data(), data.data(), data.size());
                        data = std::span<const std::byte>(reinterpret_cast<const std::byte*>(input.data()),
                                                          data.size());
                        room = delta_padding;
                    } XBUFFER_CATCH(const std::bad_alloc&) {
                        room = 0;  // read in place
                    }
                }
                Parsed parsed{};
                if constexpr (runtime_root_v<T>) {
                    parsed.schema_hash = root_schema_hash<T>(core);
                    parsed.root_type_id = root_type_id_of<T>(core);
                }
#if XBUFFER_DETAIL_BIG_ENDIAN
                // (The replica is in host order: parse compares nothing with it.)
                XBUFFER_VTRY(parse<T>(data, room, cursor, old_used, scratch.blocks, scratch.runs, parsed, who, nullptr));
#else
                XBUFFER_VTRY(parse<T>(data, room, cursor, old_used, scratch.blocks, scratch.runs, parsed, who,
                                      has_state ? static_cast<const char*>(core.get_address()) : nullptr));
#endif
                // A payload past the replica's maximum is refused before the
                // undo copy is allocated.
                if (const std::size_t cap = core.maximum_capacity(); cap != 0 && parsed.header.used_bytes > cap)
                    [[unlikely]] {
                    scratch.refused_delta = std::span<const std::byte>(given, data.size());
                    scratch.refused_used = parsed.header.used_bytes;
                    XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, arena_failure_message);
                }
                if (parsed.key) return apply_key<T, Admit>(xbuf, parsed, cursor, who);
                if (!has_state)
                    XBUFFER_VFAIL(XException, XErrc::delta_base_mismatch,
                                  msg(who, "buffer holds no verified root of this type (ask for a key delta)"));
#if XBUFFER_DETAIL_BIG_ENDIAN
                return apply_incremental_be<T, Admit>(xbuf, parsed, cursor, who);
#else
#if defined(XBUFFER_TEST_DELTA_WIRE_PATH)
                if (test_wire_path()) return apply_incremental_be<T, Admit>(xbuf, parsed, cursor, who);
#endif
                return apply_incremental<T, Admit>(xbuf, parsed, cursor, scratch, who);
#endif
            }
        };
    } // namespace detail

    namespace detail {
        // Declared in xbuffer_proxy.hpp. Big-endian hosts widen a touch to
        // the 8-byte words it meets, as XUntypedBuffer::touch(p, bytes).
        inline void proxy_touch(XBufferCore& core, const void* p, std::size_t bytes) noexcept {
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                if (bytes == 0) return;
                const auto at = reinterpret_cast<std::uintptr_t>(p);
                const std::uintptr_t first = at & ~std::uintptr_t(7);
                const std::uintptr_t last = (at + bytes + 7u) & ~std::uintptr_t(7);
                DeltaAccess::proxy_touch(core, reinterpret_cast<const void*>(first), static_cast<std::size_t>(last - first));
            } else {
                DeltaAccess::proxy_touch(core, p, bytes);
            }
        }
        template <typename T>
        void proxy_touch_reached(XBufferCore& core, const T& value) noexcept {
            DeltaAccess::proxy_touch_reached(core, value);
        }
        inline void proxy_touch_lost(XBufferCore& core) noexcept { DeltaAccess::proxy_touch_lost(core); }
        template <typename T>
        void tx_save_reached(XBufferCore& core, const T& value) noexcept {
            if (TxLog* tx = core.tx_log())
                DeltaAccess::save_reached(reinterpret_cast<const char*>(core.arena()), *tx, value);
        }
    } // namespace detail

    namespace proxy_detail {
        // Declared in xbuffer_proxy.hpp.
        inline void touch(const Anchor& a, const void* p, std::size_t bytes) noexcept {
            if (XBufferCore* core = touching(a)) detail::proxy_touch(*core, p, bytes);
        }
        inline void touches_lost(const Anchor& a) noexcept {
            if (XBufferCore* core = touching(a)) detail::proxy_touch_lost(*core);
        }
    } // namespace proxy_detail

    template <typename T>
    void XUntypedBuffer::touch(const T& value) noexcept {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        static_assert(!std::is_pointer_v<T>, "touch(value) marks the object itself; use touch(p, bytes) for raw bytes");
        detail::DeltaAccess::touch_value(*this, value);
    }
    inline void XUntypedBuffer::touch(const void* p, std::size_t bytes) noexcept {
        if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
            // A delta's bytes are little-endian, so a scalar's changed bytes
            // sit elsewhere in it than in memory here: the touch widens to the
            // 8-byte words it meets (scalars are aligned to their size).
            if (bytes == 0) return;
            const auto at = reinterpret_cast<std::uintptr_t>(p);
            const std::uintptr_t first = at & ~std::uintptr_t(7);
            const std::uintptr_t last = (at + bytes + 7u) & ~std::uintptr_t(7);
            detail::DeltaAccess::touch(*this, reinterpret_cast<const void*>(first), static_cast<std::size_t>(last - first));
        } else {
            detail::DeltaAccess::touch(*this, p, bytes);
        }
    }
    inline void XUntypedBuffer::stop_delta_tracking() noexcept {
        detail::DeltaAccess::stop_tracking(*this);
    }
    template <typename T, typename V>
    XBUFFER_DETAIL_INLINE bool XUntypedBuffer::touch_set(T& field, const V& value) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T, V);
        if (field == value) return false;
        if constexpr (std::is_trivially_copyable_v<T> && !std::is_class_v<T> && !std::is_array_v<T> &&
                      sizeof(T) <= 8) {
            // A scalar: only the bytes that changed are touched (what a delta
            // from an XDeltaRecord::touches baseline then sends).
            std::uint64_t before = 0, after = 0;
            std::memcpy(&before, &field, sizeof(T));
            field = value;
            std::memcpy(&after, &field, sizeof(T));
            // (A value equal but for its bytes, a NaN, may change none.)
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                // The bytes copied sit at the top of the words here: shifted
                // down, byte k of the xor is byte k of the little-endian value.
                if (before != after) [[likely]]
                    detail::DeltaAccess::touch_changed(*this, &field, (before ^ after) >> (64u - 8u * sizeof(T)));
            } else {
                if (before != after) [[likely]] detail::DeltaAccess::touch_changed(*this, &field, before ^ after);
            }
        } else {
            field = value;
            touch(field);
        }
        return true;
    }

    inline void XDeltaBaseline::key_delta_into(std::string& out, XDeltaOptions options) const {
        detail::DeltaAccess::key_delta_into(*this, out, options);
    }

    inline XStatus XDeltaBaseline::try_key_delta_into(std::string& out, XDeltaOptions options) const {
        return detail::try_v([&] { return detail::DeltaAccess::key_delta_into_v(*this, out, options); });
    }

    template <typename T>
    XBUFFER_DETAIL_INLINE XDeltaStats XUntypedBuffer::save_delta_into(std::string& out, XDeltaBaseline& baseline,
                                                               XDeltaOptions options) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(), "save_delta<T>() requires an admitted fixed-schema wire type.");
        XBUFFER_DETAIL_CHECK_SENT_IMAGE(T);
        refuse_pinned_emit("save_delta<T>()", &out);
        // The short path first: its token holds only for this content and a
        // root of T that passed the general checks when the baseline
        // paired; a recorded failure drops it (the general path then
        // refuses).
        if (!options.digest && !options.whole_blocks) [[likely]] {
            if (XDeltaStats stats; detail::DeltaAccess::publish_touches<T>(*this, baseline, out, stats)) [[likely]]
                return stats;
        }
        return save_delta_into_general<T>(out, baseline, options);
    }

    template <typename T>
    XBUFFER_DETAIL_NOINLINE detail::vstatus XUntypedBuffer::save_delta_into_general_v(
        std::string& out, XDeltaBaseline& baseline, XDeltaOptions options, XDeltaStats& out_stats) {
        XBUFFER_VTRY(refuse_failed_emit_v(out));
        if (detail::DeltaAccess::has_pending(baseline)) [[unlikely]] {
            out_stats = detail::DeltaAccess::take_pending(baseline, out);
            return detail::vok();
        }
        XBufferCore::WholeImage whole(*this);
        XBUFFER_VTRY(whole.status());
        if (this->incomplete_in_scope()) [[unlikely]]
            XBUFFER_VTRY(detail::VerifiedPathsAccess::complete_in_scope_v(*this, whole, detail::root_ops_of<T>(*this)));
        T* root_ptr;
        if (this->template root_is<T>()) [[likely]] {
            // The root key is T's: the checks below hold (root<T>()).
            root_ptr = detail::image_root<T>(*this);
        } else {
            XBUFFER_VTRY(require_typed_root_access_v("save_delta<T>(): unverified payload cannot be relabeled as verified"));
            XBUFFER_VTRY(require_schema_match_v<T>("save_delta<T>(): schema mismatch for requested root type"));
            root_ptr = detail::find_root<T>(*this);
            if (!root_ptr)
                XBUFFER_VFAIL(XException, XErrc::no_root, "save_delta<T>(): no root object of requested type");
        }
        XBUFFER_VTRY(ensure_hole_table_v(*root_ptr));
        return detail::DeltaAccess::encode_v<T>(*this, out, baseline, options, out_stats);
    }

    template <typename T>
    XBUFFER_DETAIL_NOINLINE XDeltaStats XUntypedBuffer::save_delta_into_general(std::string& out, XDeltaBaseline& baseline,
                                                                         XDeltaOptions options) {
        if (refuse_failed_emit(out)) return XDeltaStats{};
        if (detail::DeltaAccess::has_pending(baseline)) [[unlikely]] return detail::DeltaAccess::take_pending(baseline, out);
        XBufferCore::WholeImage whole(*this);
        XBUFFER_VREQUIRE(whole.status());
        if (this->incomplete_in_scope()) [[unlikely]]
            XBUFFER_VREQUIRE(detail::VerifiedPathsAccess::complete_in_scope_v(*this, whole, detail::root_ops_of<T>(*this)));
        T* root_ptr;
        if (this->template root_is<T>()) [[likely]] {
            // The root key is T's: the checks below hold (root<T>()).
            root_ptr = detail::image_root<T>(*this);
        } else {
            require_typed_root_access("save_delta<T>(): unverified payload cannot be relabeled as verified");
            require_schema_match<T>("save_delta<T>(): schema mismatch for requested root type");
            root_ptr = detail::find_root<T>(*this);
            if (!root_ptr) XBUFFER_THROW(XException(XErrc::no_root, "save_delta<T>(): no root object of requested type"));
        }
        ensure_hole_table(*root_ptr);
        return detail::DeltaAccess::encode<T>(*this, out, baseline, options);
    }

    template <typename T>
    XResult<XDeltaStats> XUntypedBuffer::try_save_delta_into(std::string& out, XDeltaBaseline& baseline,
                                                      XDeltaOptions options) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(), "save_delta<T>() requires an admitted fixed-schema wire type.");
        XBUFFER_DETAIL_CHECK_SENT_IMAGE(T);
        XDeltaStats stats{};
        return detail::try_v_into(stats, [&]() -> detail::vstatus {
            XBUFFER_VTRY(refuse_pinned_emit_v("save_delta<T>()", &out));
            if (!options.digest && !options.whole_blocks) [[likely]] {
                if (detail::DeltaAccess::publish_touches<T>(*this, baseline, out, stats)) [[likely]]
                    return detail::vok();
            }
            return save_delta_into_general_v<T>(out, baseline, options, stats);
        });
    }

    template <typename T>
    XBUFFER_DETAIL_INLINE std::size_t XUntypedBuffer::save_delta_into(std::span<char> out, XDeltaBaseline& baseline,
                                                               XDeltaOptions options) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(), "save_delta<T>() requires an admitted fixed-schema wire type.");
        XBUFFER_DETAIL_CHECK_SENT_IMAGE(T);
        // (A recorded failure drops the touch log's token: the short path
        // does not apply then, and the general one refuses.)
        refuse_pinned_emit("save_delta<T>()");
        std::size_t n = 0;
        if (!options.digest && !options.whole_blocks &&
            detail::DeltaAccess::publish_touches<T>(*this, baseline, out.data(), out.size(), n)) [[likely]]
            return n;
        return detail::DeltaAccess::save_into_span<T>(*this, out, baseline, detail::DeltaAccess::options_word(options));
    }

    template <typename T>
    XResult<std::size_t> XUntypedBuffer::try_save_delta_into(std::span<char> out, XDeltaBaseline& baseline,
                                                      XDeltaOptions options) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        static_assert(::xbuffer::detail::explain_wire_admission<std::remove_cvref_t<T>>(), "save_delta<T>() requires an admitted fixed-schema wire type.");
        XBUFFER_DETAIL_CHECK_SENT_IMAGE(T);
        std::size_t n = 0;
        return detail::try_v_into(n, [&]() -> detail::vstatus {
            XBUFFER_VTRY(refuse_pinned_emit_v("save_delta<T>()"));
            if (!options.digest && !options.whole_blocks &&
                detail::DeltaAccess::publish_touches<T>(*this, baseline, out.data(), out.size(), n)) [[likely]]
                return detail::vok();
            return detail::DeltaAccess::save_into_span_v<T>(
                *this, out, baseline, detail::DeltaAccess::options_word(options), n);
        });
    }

    template <typename T>
    std::string XUntypedBuffer::save_delta(XDeltaBaseline& baseline, XDeltaOptions options) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        std::string out;
        (void)save_delta_into<T>(out, baseline, options);
        return out;
    }

    template <typename T>
    XResult<std::string> XUntypedBuffer::try_save_delta(XDeltaBaseline& baseline, XDeltaOptions options) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        std::string out;
        auto stats = try_save_delta_into<T>(out, baseline, options);
        if (!stats) return std::move(stats).error();
        return XResult<std::string>(std::move(out));
    }

    template <typename T>
    void XUntypedBuffer::apply_delta_verified(XByteView delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        XBUFFER_VREQUIRE(detail::DeltaAccess::apply<T>(*this, delta, cursor));
    }

    template <typename T>
    XStatus XUntypedBuffer::try_apply_delta_verified(XByteView delta, XDeltaCursor& cursor) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        return detail::try_v([&] { return detail::DeltaAccess::apply<T>(*this, delta, cursor); });
    }

} // namespace xbuffer
