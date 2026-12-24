#ifndef XBUFFER_SHARED_DELTA_HPP
#define XBUFFER_SHARED_DELTA_HPP

// Shared deltas (XS 2.0): record bodies a server writes once per entity and tick and
// copies into every message whose connection holds the entity. Record codec, sender
// and the receive engine of XReceiver::apply_sync. Format: docs/SHARED_DELTA.md.

#include "xbuffer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace xbuffer::xsync {
    inline constexpr std::uint8_t kFormat = 0x02;
    inline constexpr std::uint8_t kFlagKey = 0x01;
    /// Bytes of the head before the stream (or the root, without the KEY flag).
    inline constexpr std::size_t kSyncHead = 8;
    /// Bytes kept readable past a body source's end and writable past a message's end:
    /// a short body is two 16-byte moves.
    inline constexpr std::size_t kSyncSlack = 32;
    /// Ops in one section at most (its count has 24 bits).
    inline constexpr std::uint32_t kSyncSectionMax = (std::uint32_t(1) << 24) - 1;
    /// Tables 0 (the root) to 63.
    inline constexpr unsigned kSyncTables = 64;
    enum XSyncKind : std::uint8_t { enter = 0, change = 1, leave = 2 };

    namespace sd_detail {
        // Integers of a message are little-endian; a big-endian host reverses them here and
        // a record's bytes through portable_codec<R>::reverse_slice (contrib/portable).
        template <class M> XBUFFER_DETAIL_INLINE M le(M v) noexcept {
            if constexpr (sizeof(M) == 2) return M(std::uint16_t(std::uint16_t(v) >> 8 | std::uint16_t(v) << 8));
            else if constexpr (sizeof(M) == 4) return M(::xbuffer::detail::byteswap32(std::uint32_t(v)));
            else if constexpr (sizeof(M) == 8) return M(::xbuffer::detail::byteswap64(std::uint64_t(v)));
            else return v;
        }
        template <class M> XBUFFER_DETAIL_INLINE M load(const char* p) noexcept {
            M v;
            std::memcpy(&v, p, sizeof v);
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) v = le(v);
            return v;
        }
        template <class M> XBUFFER_DETAIL_INLINE void store(char* p, M v) noexcept {
            if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) v = le(v);
            std::memcpy(p, &v, sizeof v);
        }
        template <class R, std::size_t At, std::size_t Len> XBUFFER_DETAIL_INLINE void wire_order(char* p) noexcept {
            static_assert(::xbuffer::detail::portable_codec<R>::slice_is_whole(At, Len),
                          "XBuffer: a slice of a record cuts a multi-byte value (big-endian shared delta)");
            ::xbuffer::detail::portable_codec<R>::reverse_slice(p, At, Len);
        }
        template <class E> XBUFFER_DETAIL_INLINE void wire_order_each(char* p, std::size_t n) noexcept {
            for (std::size_t e = 0; e < n; ++e) wire_order<E, 0, sizeof(E)>(p + e * sizeof(E));
        }

        // Up to 32 bytes it moves 32 (kSyncSlack past n on both sides).
        XBUFFER_DETAIL_INLINE void copy_body(char* d, const char* s, std::size_t n) noexcept {
            if (n <= 32) {
                std::memcpy(d, s, 16);
                std::memcpy(d + 16, s + 16, 16);
            } else if (n <= 64) {
                std::memcpy(d, s, 32);
                std::memcpy(d + n - 32, s + n - 32, 32);
            } else std::memcpy(d, s, n);
        }

        // 64 < n <= 256, without a call: the caller keeps its values in caller-saved registers.
        XBUFFER_DETAIL_INLINE void copy_mid(char* d, const char* s, std::size_t n) noexcept {
            std::memcpy(d, s, 64);
            if (n > 128) {
                std::memcpy(d + 64, s + 64, 64);
                if (n > 192) std::memcpy(d + 128, s + 128, 64);
            }
            std::memcpy(d + n - 64, s + n - 64, 64);
        }

        template <std::size_t N>
        using mask_t = std::conditional_t<(N <= 8), std::uint8_t,
                       std::conditional_t<(N <= 16), std::uint16_t,
                       std::conditional_t<(N <= 32), std::uint32_t, std::uint64_t>>>;
        template <std::size_t N>
        inline constexpr std::uint64_t low_bits = N >= 64 ? ~std::uint64_t(0) : (std::uint64_t(1) << N) - 1;
    } // namespace sd_detail

    // Storage only grows and is never zero filled; clear() keeps it.
    class XSyncOut {
    public:
        XSyncOut() = default;
        XSyncOut(const XSyncOut& o) { append(o.data(), o.size()); }
        XSyncOut& operator=(const XSyncOut& o) {
            if (this != &o) { len_ = 0; append(o.data(), o.size()); }
            return *this;
        }
        XSyncOut(XSyncOut&& o) noexcept : buf_(std::move(o.buf_)), len_(o.len_), cap_(o.cap_) { o.len_ = o.cap_ = 0; }
        XSyncOut& operator=(XSyncOut&& o) noexcept {
            buf_ = std::move(o.buf_); len_ = o.len_; cap_ = o.cap_; o.len_ = o.cap_ = 0;
            return *this;
        }

        void clear() noexcept { len_ = 0; }
        bool empty() const noexcept { return len_ == 0; }
        std::size_t size() const noexcept { return len_; }
        std::size_t capacity() const noexcept { return cap_; }
        char* data() noexcept { return buf_.get(); }
        const char* data() const noexcept { return buf_.get(); }
        std::string_view view() const noexcept { return {buf_.get(), len_}; }
        char& operator[](std::size_t i) noexcept { return buf_[i]; }
        char operator[](std::size_t i) const noexcept { return buf_[i]; }

        // At least n writable bytes after the end; commit(k) then keeps the first k of them.
        char* tail(std::size_t n) {
            if (cap_ - len_ < n) grow(n);
            return buf_.get() + len_;
        }
        void commit(std::size_t k) noexcept { len_ += k; }
        void push_back(char c) { *tail(1) = c; ++len_; }
        void append(const char* p, std::size_t n) {
            if (n == 0) return;
            std::memcpy(tail(n), p, n);
            len_ += n;
        }
        void truncate(std::size_t n) noexcept { len_ = n; }
        void reserve(std::size_t n) { if (n > cap_) grow(n - len_); }

    private:
        XBUFFER_DETAIL_NOINLINE void grow(std::size_t n) {
            std::size_t c = cap_ * 2;
            if (c < len_ + n) c = len_ + n;
            if (c < 256) c = 256;
            std::unique_ptr<char[]> b(new char[c]);
            if (len_) std::memcpy(b.get(), buf_.get(), len_);
            buf_ = std::move(b);
            cap_ = c;
        }
        std::unique_ptr<char[]> buf_;
        std::size_t len_ = 0, cap_ = 0;
    };

    namespace sd_detail {
        using xbuffer::detail::fixed_size_scalar;
        using xbuffer::detail::is_fixed_flat_map_v;
        using xbuffer::detail::is_fixed_flat_set_v;
        using xbuffer::detail::is_fixed_string_v;
        using xbuffer::detail::is_fixed_vector_v;

        enum : std::uint8_t { kNone = 0, kPlain = 1, kBool = 2 };

        template <class> inline constexpr bool always_false = false;

        template <class E> consteval bool enum_fixed() {
            if constexpr (!std::is_enum_v<E>) return false;
            else return requires(std::underlying_type_t<E> v) { E{v}; };
        }

        template <class U> constexpr bool is_container() {
            return is_fixed_string_v<U> || is_fixed_vector_v<U> || is_fixed_flat_set_v<U> || is_fixed_flat_map_v<U>;
        }

        // kPlain, kBool, or kNone (container heads, padding).
        template <class T>
        constexpr void classify(std::uint8_t* out, std::size_t base) {
            using U = std::remove_cv_t<T>;
            if constexpr (std::is_same_v<U, bool>) {
                out[base] = kBool;
            } else if constexpr (fixed_size_scalar<U>) {
                for (std::size_t i = 0; i < sizeof(U); ++i) out[base + i] = kPlain;
            } else if constexpr (std::is_enum_v<U>) {
                static_assert(enum_fixed<U>() && !std::is_same_v<std::underlying_type_t<U>, bool>,
                              "xsync: enums need a fixed, non-bool underlying type");
                for (std::size_t i = 0; i < sizeof(U); ++i) out[base + i] = kPlain;
            } else if constexpr (is_container<U>()) {
                // a head: written only through container operations
            } else if constexpr (std::is_array_v<U>) {
                using E = std::remove_extent_t<U>;
                for (std::size_t i = 0; i < std::extent_v<U>; ++i) classify<E>(out, base + i * sizeof(E));
            } else if constexpr (std::is_class_v<U>) {
                static_assert(schema::is_described_v<U> && schema::base_count_v<U> == 0,
                              "xsync: records must be described and have no bases");
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    (classify<typename schema::member_t<U, I>::type>(out, base + schema::member_t<U, I>::offset), ...);
                }(std::make_index_sequence<schema::member_count_v<U>>{});
            } else {
                static_assert(always_false<U>, "xsync: unsupported field type");
            }
        }

        template <class C, std::size_t Off> struct Slot { using type = C; static constexpr std::size_t offset = Off; };
        template <class... S> struct List { static constexpr std::size_t size = sizeof...(S); };
        template <class... L> struct Concat;
        template <> struct Concat<> { using type = List<>; };
        template <class... A> struct Concat<List<A...>> { using type = List<A...>; };
        template <class... A, class... B, class... R> struct Concat<List<A...>, List<B...>, R...> {
            using type = typename Concat<List<A..., B...>, R...>::type;
        };
        template <class T, std::size_t Base, class = void> struct ContainersOf;
        template <class U, std::size_t Base, class Seq> struct ArrayContainers;
        template <class U, std::size_t Base, std::size_t... I> struct ArrayContainers<U, Base, std::index_sequence<I...>> {
            using E = std::remove_extent_t<U>;
            using type = typename Concat<typename ContainersOf<E, Base + I * sizeof(E)>::type...>::type;
        };
        template <class U, std::size_t Base, class Seq> struct RecordContainers;
        template <class U, std::size_t Base, std::size_t... I> struct RecordContainers<U, Base, std::index_sequence<I...>> {
            using type = typename Concat<typename ContainersOf<typename schema::member_t<U, I>::type,
                                                               Base + schema::member_t<U, I>::offset>::type...>::type;
        };
        template <class T, std::size_t Base, class>
        struct ContainersOf {
            using U = std::remove_cv_t<T>;
            static constexpr auto pick() {
                if constexpr (is_fixed_string_v<U> || is_fixed_vector_v<U>) return List<Slot<U, Base>>{};
                else if constexpr (std::is_array_v<U>)
                    return typename ArrayContainers<U, Base, std::make_index_sequence<std::extent_v<U>>>::type{};
                else if constexpr (std::is_class_v<U> && !is_container<U>())
                    return typename RecordContainers<U, Base, std::make_index_sequence<schema::member_count_v<U>>>::type{};
                else return List<>{};
            }
            using type = decltype(pick());
        };

        template <class C> constexpr bool supported_container() {
            if constexpr (is_fixed_flat_set_v<C> || is_fixed_flat_map_v<C>) return false;
            else if constexpr (is_fixed_string_v<C>) return true;
            else {
                using E = typename C::value_type;
                return std::is_trivially_copyable_v<E> && ContainersOf<E, 0>::type::size == 0;
            }
        }
        template <class S> constexpr bool slot_supported() { return supported_container<typename S::type>(); }
        template <class... S> constexpr bool all_supported(List<S...>) { return (slot_supported<S>() && ...); }

        template <class T> struct Info {
            static constexpr std::size_t size = sizeof(T);
            static constexpr std::array<std::uint8_t, size> classes = [] {
                std::array<std::uint8_t, size> a{};
                classify<T>(a.data(), 0);
                return a;
            }();
            // Runs of plain bytes (plain and bool), in order.
            static constexpr std::size_t run_count = [] {
                std::size_t n = 0;
                for (std::size_t i = 0; i < size; ++i) if (classes[i] && (i == 0 || !classes[i - 1])) ++n;
                return n;
            }();
            struct Run { std::uint32_t at, len; };
            static constexpr std::array<Run, run_count> runs = [] {
                std::array<Run, run_count> r{};
                std::size_t n = 0;
                for (std::size_t i = 0; i < size; ++i) {
                    if (!classes[i]) continue;
                    if (i == 0 || !classes[i - 1]) r[n++] = Run{std::uint32_t(i), 0};
                    ++r[n - 1].len;
                }
                return r;
            }();
            static constexpr std::size_t plain_bytes = [] { std::size_t n = 0; for (auto c : classes) n += c != 0; return n; }();
            // Bool bytes: their offsets in T, and in the runs laid end to end (a whole body).
            static constexpr std::size_t bool_count = [] { std::size_t n = 0; for (auto c : classes) n += c == kBool; return n; }();
            static constexpr std::array<std::uint32_t, bool_count> bools = [] {
                std::array<std::uint32_t, bool_count> a{};
                std::size_t n = 0;
                for (std::size_t i = 0; i < size; ++i) if (classes[i] == kBool) a[n++] = std::uint32_t(i);
                return a;
            }();
            static constexpr std::array<std::uint32_t, bool_count> packed_bools = [] {
                std::array<std::uint32_t, bool_count> a{};
                std::size_t n = 0, at = 0;
                for (std::size_t i = 0; i < size; ++i) {
                    if (classes[i] == kBool) a[n++] = std::uint32_t(at);
                    at += classes[i] != 0;
                }
                return a;
            }();
            using containers = typename ContainersOf<T, 0>::type;
            static constexpr std::size_t container_count = containers::size;
            static_assert(container_count <= 64, "xsync: at most 64 containers per record");
        };

        template <std::size_t N>
        XBUFFER_DETAIL_INLINE bool bools_ok(const char* p, const std::array<std::uint32_t, N>& at) noexcept {
            unsigned bad = 0;
            for (std::size_t i = 0; i < N; ++i) bad |= static_cast<unsigned char>(p[at[i]]);
            return bad <= 1;
        }

        template <class C, std::size_t Off, class T> C& at(T& rec) noexcept {
            return *std::launder(reinterpret_cast<C*>(reinterpret_cast<unsigned char*>(&rec) + Off));
        }
        template <class C, std::size_t Off, class T> const C& at(const T& rec) noexcept {
            return *std::launder(reinterpret_cast<const C*>(reinterpret_cast<const unsigned char*>(&rec) + Off));
        }

        template <class... S, class F> XBUFFER_DETAIL_INLINE void each(List<S...>, F&& f) {
            std::uint32_t k = 0;
            (f.template operator()<typename S::type, S::offset>(k++), ...);
        }

        // A container in a body: u32 count, then the bytes.

        template <class C> XBUFFER_DETAIL_INLINE std::size_t container_bytes(const C& c) noexcept {
            if constexpr (is_fixed_string_v<C>) return c.view().size();
            else return c.size() * sizeof(typename C::value_type);
        }
        template <class C> XBUFFER_DETAIL_INLINE bool container_empty(const C& c) noexcept {
            if constexpr (is_fixed_string_v<C>) return c.view().empty();
            else return c.size() == 0;
        }
        // d has 4 + container_bytes(c) bytes.
        template <class C> XBUFFER_DETAIL_INLINE char* put_container(char* d, const C& c) noexcept {
            if constexpr (is_fixed_string_v<C>) {
                const std::string_view v = c.view();
                store<std::uint32_t>(d, std::uint32_t(v.size()));
                if (!v.empty()) std::memcpy(d + 4, v.data(), v.size());
                return d + 4 + v.size();
            } else {
                const std::size_t b = c.size() * sizeof(typename C::value_type);
                store<std::uint32_t>(d, std::uint32_t(c.size()));
                if (b) std::memcpy(d + 4, c.data(), b);
                if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) wire_order_each<typename C::value_type>(d + 4, c.size());
                return d + 4 + b;
            }
        }
        template <class C> XBUFFER_DETAIL_INLINE const char* apply_container(C& c, const char* p) {
            const std::uint32_t n = load<std::uint32_t>(p);
            p += 4;
            if constexpr (is_fixed_string_v<C>) {
                static_cast<XString&>(c).assign(std::string_view(p, n));
                return p + n;
            } else {
                using E = typename C::value_type;
                c.assign_bytes(p, n);  // the wire's bytes need not be aligned for E: no E* to them
                if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) wire_order_each<E>(reinterpret_cast<char*>(c.data()), n);
                return p + std::size_t(n) * sizeof(E);
            }
        }
        // nullptr when it does not fit in [p, end) or an element's bool is not 0 or 1.
        template <class C> XBUFFER_DETAIL_INLINE const char* check_container(const char* p, const char* end) noexcept {
            if (end - p < 4) return nullptr;
            const std::uint32_t n = load<std::uint32_t>(p);
            p += 4;
            const std::size_t left = std::size_t(end - p);
            if constexpr (is_fixed_string_v<C>) {
                if (left < n || n >= XBufferCore::MAX_PAYLOAD) return nullptr;
                return p + n;
            } else {
                using E = typename C::value_type;
                if (left / sizeof(E) < n || std::size_t(n) * sizeof(E) >= XBufferCore::MAX_PAYLOAD) return nullptr;
                if constexpr (Info<E>::bool_count != 0)
                    for (std::uint32_t e = 0; e < n; ++e)
                        if (!bools_ok(p + std::size_t(e) * sizeof(E), Info<E>::bools)) return nullptr;
                return p + std::size_t(n) * sizeof(E);
            }
        }
        template <class C> XBUFFER_DETAIL_INLINE void clear_container(C& c) {
            if (!container_empty(c)) c.clear();
        }
        template <class C> bool same_container(const C& a, const C& b) noexcept {
            if constexpr (is_fixed_string_v<C>) return a.view() == b.view();
            else {
                using E = typename C::value_type;
                if (a.size() != b.size()) return false;
                for (std::size_t e = 0; e < a.size(); ++e)
                    for (const auto& r : Info<E>::runs)
                        if (std::memcmp(reinterpret_cast<const unsigned char*>(&a.data()[e]) + r.at,
                                        reinterpret_cast<const unsigned char*>(&b.data()[e]) + r.at, r.len) != 0) return false;
                return true;
            }
        }

        template <class T> struct Whole {
            using I = Info<T>;
            static_assert(all_supported(typename I::containers{}),
                          "xsync: containers must be strings or vectors of elements without containers");
            static constexpr std::size_t C = I::container_count;
            using CMask = mask_t<C>;
            // Plain bytes only, no padding: the body is T's bytes.
            static constexpr bool flat = C == 0 && I::plain_bytes == sizeof(T);
            static constexpr std::size_t fixed = I::plain_bytes + (C ? sizeof(CMask) : 0);

            XBUFFER_DETAIL_INLINE static std::size_t room(const T& r) noexcept {
                std::size_t n = fixed;
                if constexpr (C > 0)
                    each(typename I::containers{}, [&]<class Ct, std::size_t Off>(std::uint32_t) XBUFFER_DETAIL_LAMBDA_INLINE {
                        n += 4 + container_bytes(at<Ct, Off>(r));
                    });
                return n;
            }
            XBUFFER_DETAIL_INLINE static char* put(char* d, const T& r) noexcept {
                const auto* s = reinterpret_cast<const char*>(&r);
                if constexpr (flat) {
                    if constexpr (sizeof(T) == 16 && alignof(T) >= 8) {
                        // Two 8-byte copies: one of 16 stalls store forwarding when r was just
                        // built from two 64-bit scalars.
                        std::memcpy(d, s, 8);
                        std::memcpy(d + 8, s + 8, 8);
                    } else {
                        std::memcpy(d, s, sizeof(T));
                    }
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) wire_order<T, 0, sizeof(T)>(d);
                    return d + sizeof(T);
                } else {
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                        [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                            ((std::memcpy(d, s + I::runs[K].at, I::runs[K].len),
                              wire_order<T, I::runs[K].at, I::runs[K].len>(d), d += I::runs[K].len), ...);
                        }(std::make_index_sequence<I::run_count>{});
                    } else {
                    [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                        ((std::memcpy(d, s + I::runs[K].at, I::runs[K].len), d += I::runs[K].len), ...);
                    }(std::make_index_sequence<I::run_count>{});
                    }
                    if constexpr (C > 0) {
                        char* const cm = d;
                        d += sizeof(CMask);
                        CMask m = 0;
                        each(typename I::containers{}, [&]<class Ct, std::size_t Off>(std::uint32_t k) XBUFFER_DETAIL_LAMBDA_INLINE {
                            const Ct& c = at<Ct, Off>(r);
                            if (container_empty(c)) return;
                            d = put_container(d, c);
                            m = CMask(m | (CMask(1) << k));
                        });
                        store<CMask>(cm, m);
                    }
                    return d;
                }
            }
            XBUFFER_DETAIL_INLINE static const char* apply(const char* p, T& r) {
                auto* d = reinterpret_cast<char*>(&r);
                if constexpr (flat) {
                    std::memcpy(d, p, sizeof(T));
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) wire_order<T, 0, sizeof(T)>(d);
                    return p + sizeof(T);
                } else {
                    if constexpr (XBUFFER_DETAIL_BIG_ENDIAN) {
                        [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                            ((std::memcpy(d + I::runs[K].at, p, I::runs[K].len),
                              wire_order<T, I::runs[K].at, I::runs[K].len>(d + I::runs[K].at), p += I::runs[K].len), ...);
                        }(std::make_index_sequence<I::run_count>{});
                    } else {
                    [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                        ((std::memcpy(d + I::runs[K].at, p, I::runs[K].len), p += I::runs[K].len), ...);
                    }(std::make_index_sequence<I::run_count>{});
                    }
                    if constexpr (C > 0) {
                        const CMask m = load<CMask>(p);
                        p += sizeof(CMask);
                        each(typename I::containers{}, [&]<class Ct, std::size_t Off>(std::uint32_t k) XBUFFER_DETAIL_LAMBDA_INLINE {
                            Ct& c = at<Ct, Off>(r);
                            if (m >> k & 1u) p = apply_container(c, p);
                            else clear_container(c);
                        });
                    }
                    return p;
                }
            }
            // nullptr when it does not check: cut by end, a bool not 0 or 1, a mask bit past
            // the containers, a container that does not fit.
            static const char* checked_end(const char* p, const char* end) noexcept {
                if (std::size_t(end - p) < fixed) return nullptr;
                if constexpr (I::bool_count != 0) if (!bools_ok(p, I::packed_bools)) return nullptr;
                p += I::plain_bytes;
                if constexpr (C > 0) {
                    const std::uint64_t m = load<CMask>(p);
                    p += sizeof(CMask);
                    if (m & ~low_bits<C>) return nullptr;
                    each(typename I::containers{}, [&]<class Ct, std::size_t Off>(std::uint32_t k) XBUFFER_DETAIL_LAMBDA_INLINE {
                        if (p && (m >> k & 1u)) p = check_container<Ct>(p, end);
                    });
                }
                return p;
            }
            static void clear(T& r) {
                auto* d = reinterpret_cast<unsigned char*>(&r);
                for (const auto& run : I::runs) std::memset(d + run.at, 0, run.len);
                if constexpr (C > 0)
                    each(typename I::containers{}, [&]<class Ct, std::size_t Off>(std::uint32_t) { clear_container(at<Ct, Off>(r)); });
            }
            static bool same(const T& a, const T& b) noexcept {
                const auto* x = reinterpret_cast<const unsigned char*>(&a);
                const auto* y = reinterpret_cast<const unsigned char*>(&b);
                for (const auto& run : I::runs) if (std::memcmp(x + run.at, y + run.at, run.len) != 0) return false;
                bool eq = true;
                if constexpr (C > 0)
                    each(typename I::containers{}, [&]<class Ct, std::size_t Off>(std::uint32_t) {
                        eq = eq && same_container(at<Ct, Off>(a), at<Ct, Off>(b));
                    });
                return eq;
            }
        };

        enum : std::uint8_t { kMemberPlain = 0, kMemberStr = 1, kMemberVec = 2, kMemberWhole = 3 };

        // Member K of F (the first version of T's add-only family) as T holds it: plain
        // bytes of F's member size, or T's member of the same name (a container, or a
        // record holding containers, which the family keeps in place).
        template <class T, class F, std::size_t K>
        struct numbered_member {
            using first_type = std::remove_cv_t<typename schema::member_t<F, K>::type>;
            static constexpr bool bytes = !is_container<first_type>() && ContainersOf<first_type, 0>::type::size == 0;
            static consteval std::size_t own_index() {
                std::size_t found = schema::member_count_v<T>;
                [&]<std::size_t... I>(std::index_sequence<I...>) consteval {
                    ((schema::member_t<T, I>::name == schema::member_t<F, K>::name ? (void)(found = I) : (void)0), ...);
                }(std::make_index_sequence<schema::member_count_v<T>>{});
                return found;
            }
            template <bool Bytes, class = void> struct pick { using type = first_type; };
            template <class Unused> struct pick<false, Unused> {
                using type = std::remove_cv_t<typename schema::member_t<T, own_index()>::type>;
            };
            using type = typename pick<bytes>::type;
        };
        template <class T, std::size_t K>
        struct numbered_member<T, T, K> {
            using type = std::remove_cv_t<typename schema::member_t<T, K>::type>;
        };

        // The members a change body names: those of the first version of T's add-only
        // family (docs/SCHEMA_EVOLUTION.md section 4), so versions read each other's bodies.
        template <class T> struct Members {
            using First = std::conditional_t<in_schema_family_v<T>, schema_family_first_t<T>, T>;
            static constexpr std::size_t N = schema::member_count_v<First>;
            static_assert(N >= 1 && N <= 64, "xsync: a record has 1 to 64 members (group more in nested records)");
            using Mask = mask_t<N>;
            template <std::size_t K> using type = typename numbered_member<T, First, K>::type;
            template <std::size_t K> static constexpr std::size_t offset = schema::member_t<First, K>::offset;
            template <std::size_t K> static constexpr std::uint8_t kind_of() {
                using U = type<K>;
                if constexpr (is_fixed_string_v<U>) return kMemberStr;
                else if constexpr (is_fixed_vector_v<U>) return kMemberVec;
                else if constexpr (ContainersOf<U, 0>::type::size != 0) return kMemberWhole;
                else return kMemberPlain;
            }
            template <std::size_t K> static constexpr std::uint8_t kind = kind_of<K>();
            template <std::size_t K> static constexpr std::size_t size = sizeof(type<K>);
            template <std::size_t K> static constexpr auto bools = [] {
                constexpr std::size_t lo = offset<K>, hi = offset<K> + sizeof(type<K>);
                constexpr std::size_t n = [] {
                    std::size_t c = 0;
                    for (std::size_t i = lo; i < hi; ++i) c += Info<T>::classes[i] == kBool;
                    return c;
                }();
                std::array<std::uint32_t, n> a{};
                std::size_t c = 0;
                for (std::size_t i = lo; i < hi; ++i) if (Info<T>::classes[i] == kBool) a[c++] = std::uint32_t(i - lo);
                return a;
            }();
            static constexpr std::uint64_t plain_mask = [] {
                std::uint64_t m = 0;
                [&]<std::size_t... K>(std::index_sequence<K...>) {
                    ((m |= kind<K> == kMemberPlain ? std::uint64_t(1) << K : 0), ...);
                }(std::make_index_sequence<N>{});
                return m;
            }();
            static constexpr std::uint64_t plain_bool_mask = [] {
                std::uint64_t mask = 0;
                if constexpr (Info<T>::bool_count != 0) {
                    [&]<std::size_t... K>(std::index_sequence<K...>) {
                        ((mask |= kind<K> == kMemberPlain && bools<K>.size() != 0 ? std::uint64_t(1) << K : 0), ...);
                    }(std::make_index_sequence<N>{});
                }
                return mask;
            }();
            static constexpr std::uint64_t all = low_bits<N>;
            static constexpr std::uint64_t container_mask = all & ~plain_mask;
            static constexpr std::size_t container_member_count = std::size_t(std::popcount(container_mask));

            template <std::size_t S>
            static constexpr std::uint64_t plain_size_mask = [] {
                std::uint64_t m = 0;
                [&]<std::size_t... K>(std::index_sequence<K...>) {
                    ((m |= (kind<K> == kMemberPlain && size<K> == S) ? std::uint64_t(1) << K : 0), ...);
                }(std::make_index_sequence<N>{});
                return m;
            }();
            static constexpr std::uint64_t plain_other_mask =
                plain_mask & ~(plain_size_mask<1> | plain_size_mask<2> | plain_size_mask<4> | plain_size_mask<8>);
            static constexpr std::size_t plain_max_bytes = [] {
                std::size_t s = 0;
                [&]<std::size_t... K>(std::index_sequence<K...>) {
                    ((s += kind<K> == kMemberPlain ? size<K> : 0), ...);
                }(std::make_index_sequence<N>{});
                return s;
            }();

            struct PlainGroup {
                std::uint8_t lo;
                std::uint8_t hi;
                std::uint8_t count;
                std::uint8_t elem_sz;
                bool uniform_loop;
                std::uint32_t base_off;
                std::uint64_t mask;
            };
            static constexpr std::array<std::uint8_t, N> kinds = [] {
                std::array<std::uint8_t, N> a{};
                [&]<std::size_t... K>(std::index_sequence<K...>) { ((a[K] = kind<K>), ...); }(std::make_index_sequence<N>{});
                return a;
            }();
            static constexpr std::array<std::uint32_t, N> offsets = [] {
                std::array<std::uint32_t, N> a{};
                [&]<std::size_t... K>(std::index_sequence<K...>) { ((a[K] = std::uint32_t(offset<K>)), ...); }(std::make_index_sequence<N>{});
                return a;
            }();
            static constexpr std::array<std::uint32_t, N> sizes = [] {
                std::array<std::uint32_t, N> a{};
                [&]<std::size_t... K>(std::index_sequence<K...>) { ((a[K] = std::uint32_t(size<K>)), ...); }(std::make_index_sequence<N>{});
                return a;
            }();
            static constexpr auto build_plain_groups() {
                std::array<PlainGroup, N> g{};
                std::size_t gn = 0;
                auto uniform_run_at = [&](std::size_t idx) -> std::size_t {
                    if (idx >= N || kinds[idx] != kMemberPlain) return 0;
                    const std::uint32_t sz = sizes[idx];
                    if (sz != 1 && sz != 2 && sz != 4 && sz != 8) return 0;
                    std::size_t j = idx + 1;
                    while (j < N && kinds[j] == kMemberPlain && sizes[j] == sz &&
                           offsets[j] == offsets[idx] + std::uint32_t(j - idx) * sz) {
                        ++j;
                    }
                    return (j - idx >= 4) ? (j - idx) : 0;
                };
                std::size_t i = 0;
                while (i < N) {
                    if (kinds[i] != kMemberPlain) { ++i; continue; }
                    if (const std::size_t run = uniform_run_at(i)) {
                        const std::size_t hi = i + run;
                        const std::uint64_t m = ((hi == 64 ? ~std::uint64_t(0) : (std::uint64_t(1) << hi) - 1) &
                                                 ~((std::uint64_t(1) << i) - 1));
                        g[gn++] = PlainGroup{std::uint8_t(i), std::uint8_t(hi), std::uint8_t(run),
                                             std::uint8_t(sizes[i]), true, offsets[i], m};
                        i = hi;
                        continue;
                    }
                    const std::size_t lo = i;
                    std::uint64_t m = 0;
                    std::size_t cnt = 0;
                    while (i < N && cnt < 8) {
                        if (kinds[i] == kMemberPlain) {
                            if (i > lo && uniform_run_at(i) != 0) break;
                            m |= std::uint64_t(1) << i;
                            ++cnt;
                        }
                        ++i;
                    }
                    g[gn++] = PlainGroup{std::uint8_t(lo), std::uint8_t(i), std::uint8_t(cnt),
                                         0, false, 0, m};
                }
                return std::pair{g, gn};
            }
            static constexpr auto plain_groups_pair = build_plain_groups();
            static constexpr std::size_t plain_group_count = plain_groups_pair.second;
            static constexpr auto plain_groups = plain_groups_pair.first;

            template <std::size_t Lo, std::size_t Hi, class F>
            XBUFFER_DETAIL_INLINE static void for_each_uniform_bit(std::uint64_t mask, F&& f) noexcept {
                constexpr std::size_t width = Hi - Lo;
                if constexpr (width <= 32) {
                    constexpr std::uint32_t low_mask = width == 32 ? ~std::uint32_t(0) : ((std::uint32_t(1) << width) - 1u);
                    if (std::uint32_t m = std::uint32_t(mask >> Lo) & low_mask) {
                        do {
                            const unsigned idx = unsigned(std::countr_zero(m));
                            f(idx);
                            m &= m - 1;
                        } while (m);
                    }
                } else {
                    constexpr std::uint64_t low_mask = width == 64 ? ~std::uint64_t(0) : ((std::uint64_t(1) << width) - 1u);
                    if (std::uint64_t m = (mask >> Lo) & low_mask) {
                        do {
                            const unsigned idx = unsigned(std::countr_zero(m));
                            f(idx);
                            m &= m - 1;
                        } while (m);
                    }
                }
            }

            template <class F> XBUFFER_DETAIL_INLINE static void container_member(unsigned k, F&& f) {
                [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                    (void)(((kind<K> != kMemberPlain && k == K) ? (f.template operator()<K>(), true) : false) || ...);
                }(std::make_index_sequence<N>{});
            }
        };
    } // namespace sd_detail

    /// Record codec for T: whole bodies (enter) and change bodies (the members a mask
    /// names). A body encoded once goes into every message carrying the entity
    /// (put_whole_op and friends); XSyncWriter can also encode in place.
    template <class T>
    struct XRecordBody {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        using whole_body = sd_detail::Whole<T>;
        static constexpr std::size_t container_count = whole_body::C;
        /// No containers: diff() and put_diff apply.
        static constexpr bool plain = container_count == 0;

        /// Bytes the whole body of r takes at most.
        XBUFFER_DETAIL_INLINE static std::size_t whole_room(const T& r) noexcept { return whole_body::room(r); }
        /// d has whole_room(r) writable bytes; returns the body's end.
        XBUFFER_DETAIL_INLINE static char* put_whole(char* d, const T& r) noexcept { return whole_body::put(d, r); }
        /// The body at p is checked, or the sender's; returns its end.
        XBUFFER_DETAIL_INLINE static const char* apply_whole(const char* p, T& r) { return whole_body::apply(p, r); }
        /// The body's end, or nullptr when it does not check.
        static const char* check_whole(const char* p, const char* end) noexcept { return whole_body::checked_end(p, end); }

        using members = sd_detail::Members<T>;
        /// T is a later version of an add-only family: a change body names the first
        /// version's members, a mask in this interface T's own (bit i: member i).
        static constexpr bool in_family = !std::is_same_v<typename members::First, T>;
        static_assert(!in_family || [] {
            using F = sd_detail::Info<typename members::First>;
            using C = sd_detail::Info<T>;
            if constexpr (F::size != C::size || F::plain_bytes != C::plain_bytes) return false;
            else {
                for (std::size_t i = 0; i < C::size; ++i)
                    if ((F::classes[i] != 0) != (C::classes[i] != 0)) return false;
                return true;
            }
        }(), "xsync: family version changed plain-byte layout (spare bytes became padding)");
        static constexpr std::size_t mask_bits = schema::member_count_v<T>;
        static_assert(mask_bits >= 1 && mask_bits <= 64, "xsync: a mask bit per member, at most 64 members");
        static constexpr std::uint64_t mask_all = sd_detail::low_bits<mask_bits>;

        /// Bytes the change body of the members in mask takes at most.
        XBUFFER_DETAIL_INLINE static std::size_t change_room(const T& r, std::uint64_t mask) noexcept {
            using M = members;
            if constexpr (in_family) mask = numbered_mask(mask);
            std::size_t n = sizeof(typename M::Mask);
            if constexpr (M::plain_max_bytes <= 256) {
                // An upper bound (<= 256 B of headroom) avoids popcount and branches.
                n += M::plain_max_bytes;
            } else {
                n += plain_change_bytes(mask);
            }
            each_container(mask, [&]<std::size_t K>() XBUFFER_DETAIL_LAMBDA_INLINE { n += member_room<K>(r); });
            return n;
        }
        /// d has change_room(r, mask) writable bytes; returns the body's end.
        XBUFFER_DETAIL_INLINE static char* put_change(char* d, const T& r, std::uint64_t mask) noexcept {
            using M = members;
            if constexpr (in_family) mask = numbered_mask(mask);
            mask &= M::all;
            sd_detail::store<typename M::Mask>(d, typename M::Mask(mask));
            d += sizeof(typename M::Mask);
#if XBUFFER_DETAIL_BIG_ENDIAN
            const WireCopy wire(r);
            const char* s = wire.bytes;
#else
            const auto* s = reinterpret_cast<const char*>(&r);
#endif
            // Runs of same-size plain scalars take a tight ctz loop, the others guarded
            // chunks with compile-time sizes.
            [&]<std::size_t... G>(std::index_sequence<G...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                (each_plain<G>(mask, [&]<std::size_t Bytes>(std::size_t at) XBUFFER_DETAIL_LAMBDA_INLINE {
                    std::memcpy(d, s + at, Bytes);
                    d += Bytes;
                }), ...);
            }(std::make_index_sequence<M::plain_group_count>{});
            each_container(mask, [&]<std::size_t K>() XBUFFER_DETAIL_LAMBDA_INLINE { d = put_member<K>(d, r); });
            return d;
        }
        /// The members of now that differ from prev (plain bytes as bytes, containers by content).
        static std::uint64_t changed(const T& now, const T& prev) noexcept {
            if constexpr (in_family) {
                return own_changed(now, prev);
            } else {
                using M = members;
                std::uint64_t m = 0;
                [&]<std::size_t... K>(std::index_sequence<K...>) {
                    ((m |= member_same<K>(now, prev) ? 0 : std::uint64_t(1) << K), ...);
                }(std::make_index_sequence<M::N>{});
                return m;
            }
        }
        /// Bytes put_diff writes at most.
        static constexpr std::size_t diff_room = sizeof(typename members::Mask) + sizeof(T);
        /// The change body of the members of now that differ from prev, written at d
        /// (diff_room bytes); prev takes them. Returns its end, or nullptr when nothing differs.
        XBUFFER_DETAIL_INLINE static char* put_diff(char* d, const T& now, T& prev) noexcept requires plain {
            using M = members;
            char* const md = d;
            d += sizeof(typename M::Mask);
            typename M::Mask mask = 0;
#if XBUFFER_DETAIL_BIG_ENDIAN
            const WireCopy now_wire(now);
            WireCopy prev_wire(prev);
            const char* s = now_wire.bytes;
            char* o = prev_wire.bytes;
#else
            const auto* s = reinterpret_cast<const char*>(&now);
            auto* o = reinterpret_cast<char*>(&prev);
#endif
            [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                ((std::memcmp(s + M::template offset<K>, o + M::template offset<K>, M::template size<K>) != 0
                      ? (void)(std::memcpy(d, s + M::template offset<K>, M::template size<K>),
                               std::memcpy(o + M::template offset<K>, s + M::template offset<K>, M::template size<K>),
                               d += M::template size<K>, mask = typename M::Mask(mask | (typename M::Mask(1) << K)))
                      : (void)0),
                 ...);
            }(std::make_index_sequence<M::N>{});
            if (!mask) return nullptr;
#if XBUFFER_DETAIL_BIG_ENDIAN
            prev_wire.store_plain(prev);
#endif
            sd_detail::store<typename M::Mask>(md, mask);
            return d;
        }
        /// The body at p is checked, or the sender's; returns its end.
        XBUFFER_DETAIL_INLINE static const char* apply_change(const char* p, T& r) {
            using M = members;
            const std::uint64_t mask = sd_detail::load<typename M::Mask>(p);
            p += sizeof(typename M::Mask);
#if XBUFFER_DETAIL_BIG_ENDIAN
            WireCopy wire(r);
            char* d = wire.bytes;
#else
            auto* d = reinterpret_cast<char*>(&r);
#endif
            [&]<std::size_t... G>(std::index_sequence<G...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                (each_plain<G>(mask, [&]<std::size_t Bytes>(std::size_t at) XBUFFER_DETAIL_LAMBDA_INLINE {
                    std::memcpy(d + at, p, Bytes);
                    p += Bytes;
                }), ...);
            }(std::make_index_sequence<M::plain_group_count>{});
#if XBUFFER_DETAIL_BIG_ENDIAN
            wire.store_plain(r);
#endif
            each_container(mask, [&]<std::size_t K>() XBUFFER_DETAIL_LAMBDA_INLINE { p = apply_member<K>(p, r); });
            return p;
        }
        /// The body's end, or nullptr when it does not check.
        static const char* check_change(const char* p, const char* end) noexcept {
            using M = members;
            if (std::size_t(end - p) < sizeof(typename M::Mask)) return nullptr;
            const std::uint64_t mask = sd_detail::load<typename M::Mask>(p);
            p += sizeof(typename M::Mask);
            if (mask & ~M::all) return nullptr;
            if (mask & M::plain_bool_mask) {
                bool ok = true;
                [&]<std::size_t... K>(std::index_sequence<K...>) {
                    ((ok = ok && (M::template kind<K> != sd_detail::kMemberPlain || !(mask >> K & 1u) || check_plain<K>(p, end))), ...);
                }(std::make_index_sequence<M::N>{});
                if (!ok) return nullptr;
            } else {
                const std::size_t bytes = plain_change_bytes(mask);
                if (std::size_t(end - p) < bytes) return nullptr;
                p += bytes;
            }
            if constexpr (M::container_mask != 0) {
                for (std::uint64_t m = mask & M::container_mask; m && p; m &= m - 1)
                    M::container_member(unsigned(std::countr_zero(m)), [&]<std::size_t K>() { p = check_member<K>(p, end); });
            }
            return p;
        }

        /// Plain bytes zero, containers empty.
        static void clear(T& r) { whole_body::clear(r); }
        /// Whether a and b hold the same plain bytes and container contents.
        static bool same(const T& a, const T& b) noexcept { return whole_body::same(a, b); }

    private:
        template <std::size_t K> using member_t = typename members::template type<K>;
        template <std::size_t K> static constexpr std::size_t member_off = members::template offset<K>;

#if XBUFFER_DETAIL_BIG_ENDIAN
        // Big-endian host: a copy of r with its plain values reversed (heads as they are).
        // T's own layout, so a later version's field over adjacent spare members goes whole.
        struct WireCopy {
            alignas(T) char bytes[sizeof(T)];
            explicit WireCopy(const T& r) noexcept {
                std::memcpy(bytes, static_cast<const void*>(&r), sizeof(T));
                sd_detail::wire_order<T, 0, sizeof(T)>(bytes);
            }
            void store_plain(T& r) noexcept {
                sd_detail::wire_order<T, 0, sizeof(T)>(bytes);
                auto* d = reinterpret_cast<char*>(&r);
                for (const auto& run : sd_detail::Info<T>::runs) std::memcpy(d + run.at, bytes + run.at, run.len);
            }
        };
#endif

        // For member i of T, the first-version members it overlaps (several when a later
        // field spans adjacent spare members).
        static constexpr auto numbered_bits = [] {
            constexpr std::size_t own = mask_bits;
            std::array<std::uint64_t, own> at{};
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                auto one = [&]<std::size_t Own>() {
                    constexpr std::size_t o = schema::member_t<T, Own>::offset;
                    constexpr std::size_t e = o + sizeof(typename schema::member_t<T, Own>::type);
                    std::uint64_t bits = 0;
                    for (std::size_t j = 0; j < members::N; ++j) {
                        const std::size_t jo = members::offsets[j];
                        const std::size_t je = jo + members::sizes[j];
                        if (jo < e && o < je) bits |= std::uint64_t(1) << j;
                    }
                    at[Own] = bits;
                };
                (one.template operator()<I>(), ...);
            }(std::make_index_sequence<own>{});
            return at;
        }();
        XBUFFER_DETAIL_INLINE static std::uint64_t numbered_mask(std::uint64_t mask) noexcept {
            static_assert([] {
                for (const std::uint64_t bits : numbered_bits)
                    if (bits == 0) return false;
                return true;
            }(), "xsync: a member of a later version outside every member of the first (XBUFFER_SCHEMA_FAMILY admits none)");
            std::uint64_t m = 0;
            [&]<std::size_t... I>(std::index_sequence<I...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                ((m |= ((mask >> I) & 1u) ? numbered_bits[I] : 0), ...);
            }(std::make_index_sequence<schema::member_count_v<T>>{});
            return m;
        }
        static std::uint64_t own_changed(const T& now, const T& prev) noexcept {
            std::uint64_t m = 0;
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                auto same = [&]<std::size_t Own>() -> bool {
                    using F = std::remove_cv_t<typename schema::member_t<T, Own>::type>;
                    constexpr std::size_t off = schema::member_t<T, Own>::offset;
                    const auto& x = sd_detail::at<F, off>(now);
                    const auto& y = sd_detail::at<F, off>(prev);
                    if constexpr (sd_detail::is_fixed_string_v<F> || sd_detail::is_fixed_vector_v<F>)
                        return sd_detail::same_container(x, y);
                    else if constexpr (sd_detail::ContainersOf<F, 0>::type::size != 0)
                        return sd_detail::Whole<F>::same(x, y);
                    else
                        return std::memcmp(&x, &y, sizeof x) == 0;
                };
                ((m |= same.template operator()<I>() ? 0 : std::uint64_t(1) << I), ...);
            }(std::make_index_sequence<schema::member_count_v<T>>{});
            return m;
        }

        XBUFFER_DETAIL_INLINE static unsigned fast_popcount32(std::uint32_t x) noexcept {
#if defined(__POPCNT__) || defined(__aarch64__) || defined(_M_ARM64)
            return unsigned(std::popcount(x));
#else
            x -= (x >> 1) & 0x55555555u;
            x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
            return unsigned((((x + (x >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
#endif
        }
        template <std::size_t S>
        XBUFFER_DETAIL_INLINE static std::size_t plain_size_room(std::uint64_t mask) noexcept {
            using M = members;
            constexpr std::uint64_t sm = M::template plain_size_mask<S>;
            if constexpr (sm == 0) {
                return 0;
            } else if constexpr (std::popcount(sm) <= 3) {
                std::size_t bytes = 0;
                [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                    (((((sm >> K) & 1u) && ((mask >> K) & 1u)) ? (void)(bytes += S) : (void)0), ...);
                }(std::make_index_sequence<M::N>{});
                return bytes;
            } else if constexpr ((sm >> 32) == 0) {
                const std::uint32_t m = std::uint32_t(mask) & std::uint32_t(sm);
                return m ? std::size_t(fast_popcount32(m)) * S : 0;
            } else {
                const std::uint64_t m = mask & sm;
                return m ? std::size_t(fast_popcount32(std::uint32_t(m)) + fast_popcount32(std::uint32_t(m >> 32))) * S : 0;
            }
        }
        XBUFFER_DETAIL_INLINE static std::size_t plain_change_bytes(std::uint64_t mask) noexcept {
            using M = members;
            constexpr auto four_byte = M::template plain_size_mask<4>;
            constexpr auto eight_byte = M::template plain_size_mask<8>;
            if constexpr (M::N <= 6 && M::plain_bool_mask == 0 && (four_byte | eight_byte) == M::all &&
                          std::popcount(four_byte) >= 2 && std::popcount(eight_byte) >= 2) {
                static constexpr auto layout = [] {
                    std::array<std::uint8_t, std::size_t(1) << M::N> table{};
                    for (std::size_t i = 1; i != table.size(); ++i) {
                        table[i] = static_cast<std::uint8_t>(table[i & (i - 1)] + M::sizes[std::countr_zero(i)]);
                    }
                    return table;
                }();
                return layout[mask & M::all];
            }
            std::size_t bytes = plain_size_room<1>(mask) + plain_size_room<2>(mask)
                              + plain_size_room<4>(mask) + plain_size_room<8>(mask);
            if constexpr (M::plain_other_mask != 0) {
                if (mask & M::plain_other_mask) {
                    [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                        (((M::plain_other_mask >> K & 1u) && (mask >> K & 1u) ? (void)(bytes += M::template size<K>) : (void)0), ...);
                    }(std::make_index_sequence<M::N>{});
                }
            }
            return bytes;
        }
        template <std::size_t G, class Copy>
        XBUFFER_DETAIL_INLINE static void each_plain(std::uint64_t mask, Copy copy) noexcept {
            using M = members;
            constexpr std::size_t kLo = M::plain_groups[G].lo;
            constexpr std::size_t kHi = M::plain_groups[G].hi;
            constexpr std::size_t kElemSz = M::plain_groups[G].elem_sz;
            constexpr std::size_t kBaseOff = M::plain_groups[G].base_off;
            if constexpr (M::plain_groups[G].uniform_loop) {
                M::template for_each_uniform_bit<kLo, kHi>(mask, [&](unsigned idx) XBUFFER_DETAIL_LAMBDA_INLINE {
                    copy.template operator()<kElemSz>(kBaseOff + std::size_t(idx) * kElemSz);
                });
            } else if (M::plain_groups[G].count == 1 || (mask & M::plain_groups[G].mask)) {
                [&]<std::size_t... I>(std::index_sequence<I...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                    ((M::template kind<kLo + I> == sd_detail::kMemberPlain && ((mask >> (kLo + I)) & 1u)
                          ? copy.template operator()<M::template size<kLo + I>>(M::template offset<kLo + I>)
                          : (void)0), ...);
                }(std::make_index_sequence<kHi - kLo>{});
            }
        }
        template <class F>
        XBUFFER_DETAIL_INLINE static void each_container(std::uint64_t mask, F&& f) {
            using M = members;
            if constexpr (M::container_mask != 0) {
                if (const std::uint64_t cm = mask & M::container_mask) {
                    if constexpr (M::container_member_count <= 8) {
                        [&]<std::size_t... K>(std::index_sequence<K...>) XBUFFER_DETAIL_LAMBDA_INLINE {
                            ((M::template kind<K> != sd_detail::kMemberPlain && ((cm >> K) & 1u)
                                  ? f.template operator()<K>() : (void)0), ...);
                        }(std::make_index_sequence<M::N>{});
                    } else {
                        for (std::uint64_t m = cm; m; m &= m - 1) M::container_member(unsigned(std::countr_zero(m)), f);
                    }
                }
            }
        }

        template <std::size_t K> XBUFFER_DETAIL_INLINE static std::size_t member_room(const T& r) noexcept {
            constexpr auto kind = members::template kind<K>;
            if constexpr (kind == sd_detail::kMemberPlain) return sizeof(member_t<K>);
            else if constexpr (kind == sd_detail::kMemberWhole) return sd_detail::Whole<member_t<K>>::room(sd_detail::at<member_t<K>, member_off<K>>(r));
            else return 4 + sd_detail::container_bytes(sd_detail::at<member_t<K>, member_off<K>>(r));
        }
        template <std::size_t K> XBUFFER_DETAIL_INLINE static char* put_member(char* d, const T& r) noexcept {
            const auto& m = sd_detail::at<member_t<K>, member_off<K>>(r);
            if constexpr (members::template kind<K> == sd_detail::kMemberWhole) return sd_detail::Whole<member_t<K>>::put(d, m);
            else if constexpr (members::template kind<K> != sd_detail::kMemberPlain) return sd_detail::put_container(d, m);
            else return d;
        }
        template <std::size_t K> XBUFFER_DETAIL_INLINE static const char* apply_member(const char* p, T& r) {
            auto& m = sd_detail::at<member_t<K>, member_off<K>>(r);
            if constexpr (members::template kind<K> == sd_detail::kMemberWhole) return sd_detail::Whole<member_t<K>>::apply(p, m);
            else if constexpr (members::template kind<K> != sd_detail::kMemberPlain) return sd_detail::apply_container(m, p);
            else return p;
        }
        template <std::size_t K> static bool check_plain(const char*& p, const char* end) noexcept {
            constexpr std::size_t n = sizeof(member_t<K>);
            if (std::size_t(end - p) < n) return false;
            if constexpr (members::template bools<K>.size() != 0)
                if (!sd_detail::bools_ok(p, members::template bools<K>)) return false;
            p += n;
            return true;
        }
        template <std::size_t K> static const char* check_member(const char* p, const char* end) noexcept {
            if constexpr (members::template kind<K> == sd_detail::kMemberWhole) return sd_detail::Whole<member_t<K>>::checked_end(p, end);
            else if constexpr (members::template kind<K> != sd_detail::kMemberPlain) return sd_detail::check_container<member_t<K>>(p, end);
            else return p;
        }
        template <std::size_t K> static bool member_same(const T& a, const T& b) noexcept {
            const auto& x = sd_detail::at<member_t<K>, member_off<K>>(a);
            const auto& y = sd_detail::at<member_t<K>, member_off<K>>(b);
            if constexpr (members::template kind<K> == sd_detail::kMemberPlain) return std::memcmp(&x, &y, sizeof x) == 0;
            else if constexpr (members::template kind<K> == sd_detail::kMemberWhole) return sd_detail::Whole<member_t<K>>::same(x, y);
            else return sd_detail::same_container(x, y);
        }
    };

    // Shared ops: an op (u32 id, then the body) appended to out, which keeps kSyncSlack
    // bytes past it; XSyncWriter::op copies it into a message under the receiver's id.
    // Each returns the op's length (it starts at out.size() before the call).

    template <class T> std::size_t put_whole_op(XSyncOut& out, std::uint32_t id, const T& r) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        char* const q = out.tail(4 + XRecordBody<T>::whole_room(r) + kSyncSlack);
        sd_detail::store<std::uint32_t>(q, id);
        const std::size_t n = std::size_t(XRecordBody<T>::put_whole(q + 4, r) - q);
        out.commit(n);
        return n;
    }
    template <class T> std::size_t put_change_op(XSyncOut& out, std::uint32_t id, const T& r, std::uint64_t mask) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        char* const q = out.tail(4 + XRecordBody<T>::change_room(r, mask) + kSyncSlack);
        sd_detail::store<std::uint32_t>(q, id);
        const std::size_t n = std::size_t(XRecordBody<T>::put_change(q + 4, r, mask) - q);
        out.commit(n);
        return n;
    }
    /// prev takes the members of now that differ; writes nothing and returns 0 when none do.
    template <class T> std::size_t put_diff_op(XSyncOut& out, std::uint32_t id, const T& now, T& prev) {
        XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(T);
        char* const q = out.tail(4 + XRecordBody<T>::diff_room + kSyncSlack);
        sd_detail::store<std::uint32_t>(q, id);
        const char* const e = XRecordBody<T>::put_diff(q + 4, now, prev);
        if (!e) return 0;
        out.commit(std::size_t(e - q));
        return std::size_t(e - q);
    }

    /// Builds one message in out: head and root record, sections (begin, ops, end; empty
    /// ones dropped), then finish(). One capacity check per op, or per section after reserve().
    class XSyncWriter {
    public:
        /// A delta: the stream's next version.
        template <class Root>
        XSyncWriter(XSyncOut& out, const Root& root, std::uint32_t version) : out_(&out) {
            XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(Root);
            start(out, root, version, 0, nullptr);
        }
        /// A key message of stream: every entry the receiver keeps enters. It takes the
        /// connection's next version, like a delta.
        template <class Root>
        XSyncWriter(XSyncOut& out, const Root& root, std::uint32_t version, std::uint64_t stream) : out_(&out) {
            XBUFFER_DETAIL_REFUSE_BIG_ENDIAN(Root);
            start(out, root, version, kFlagKey, &stream);
        }
        XSyncWriter(const XSyncWriter&) = delete;
        XSyncWriter& operator=(const XSyncWriter&) = delete;

        /// A section of leaves of n ids.
        template <class Id> XBUFFER_DETAIL_INLINE void leaves(unsigned table, const Id* ids, std::size_t n) {
            if (n > kSyncSectionMax) [[unlikely]] too_many();
            char* d = need(4 + 4 * n);
            sd_detail::store<std::uint32_t>(d, std::uint32_t(n) << 8 | code(table, XSyncKind::leave));
            for (std::size_t i = 0; i < n; ++i) sd_detail::store<std::uint32_t>(d + 4 + 4 * i, std::uint32_t(ids[i]));
            q_ = d + (n ? 4 + 4 * n : 0);
        }
        /// Starts a section of ops of one table (1 to 63) and kind.
        XBUFFER_DETAIL_INLINE void begin(unsigned table, XSyncKind kind) {
            char* d = need(4);
            sec_ = d;
            cur_ = code(table, kind);
            n_ = 0;
            q_ = d + 4;
        }
        /// At most kSyncSectionMax ops.
        XBUFFER_DETAIL_INLINE void end() {
            if (n_ > kSyncSectionMax) [[unlikely]] too_many();
            sd_detail::store<std::uint32_t>(sec_, n_ << 8 | cur_);
            q_ = n_ ? q_ : sec_;
        }
        XBUFFER_DETAIL_INLINE void leave(std::uint32_t id) {
            char* d = need(4);
            sd_detail::store<std::uint32_t>(d, id);
            q_ = d + 4;
            ++n_;
        }
        /// A shared op: len bytes at op (its id, then its body), with kSyncSlack bytes readable
        /// past them.
        XBUFFER_DETAIL_INLINE void op(const char* op, std::size_t len) {
            char* d = need(len + kSyncSlack);
            sd_detail::copy_body(d, op, len);
            q_ = d + len;
            ++n_;
        }
        /// The same, with the op's own id replaced.
        XBUFFER_DETAIL_INLINE void op(const char* op, std::size_t len, std::uint32_t id) {
            char* d = need(len + kSyncSlack);
            sd_detail::copy_body(d, op, len);
            sd_detail::store<std::uint32_t>(d, id);
            q_ = d + len;
            ++n_;
        }
        /// A shared op of len bytes, at most N (len 0: no op): N bytes, all readable at op,
        /// are copied either way, no branch on len.
        template <std::size_t N> XBUFFER_DETAIL_INLINE void op_upto(const char* op, std::size_t len) {
            char* d = need(N + kSyncSlack);
            std::memcpy(d, op, N);
            q_ = d + len;
            n_ += len != 0;
        }
        template <std::size_t N> XBUFFER_DETAIL_INLINE void op_upto(const char* op, std::size_t len, std::uint32_t id) {
            char* d = need(N + kSyncSlack);
            std::memcpy(d, op, N);
            sd_detail::store<std::uint32_t>(d, id);   // past the op when len is 0: overwritten later
            q_ = d + len;
            n_ += len != 0;
        }
        /// Room for n more bytes: ops written with op_in_room skip the capacity check (each
        /// takes its len + kSyncSlack of the room).
        XBUFFER_DETAIL_INLINE void reserve(std::size_t n) { (void)need(n); }
        XBUFFER_DETAIL_INLINE void op_in_room(const char* op, std::size_t len, std::uint32_t id) {
            char* d = q_;
            sd_detail::copy_body(d, op, len);
            sd_detail::store<std::uint32_t>(d, id);
            q_ = d + len;
            ++n_;
        }
        /// An enter op of r encoded here.
        template <class R> XBUFFER_DETAIL_INLINE void whole(std::uint32_t id, const R& r) {
            char* d = need(4 + XRecordBody<R>::whole_room(r) + kSyncSlack);
            sd_detail::store<std::uint32_t>(d, id);
            q_ = XRecordBody<R>::put_whole(d + 4, r);
            ++n_;
        }
        /// A change op of the members in mask of r encoded here. False, and nothing written,
        /// when mask is 0.
        template <class R> XBUFFER_DETAIL_INLINE bool change(std::uint32_t id, const R& r, std::uint64_t mask) {
            if (!(mask & XRecordBody<R>::mask_all)) return false;
            char* d = need(4 + XRecordBody<R>::change_room(r, mask) + kSyncSlack);
            sd_detail::store<std::uint32_t>(d, id);
            q_ = XRecordBody<R>::put_change(d + 4, r, mask);
            ++n_;
            return true;
        }
        /// A change op of the members of now that differ from prev, which takes them. False, and
        /// nothing written, when none do.
        template <class R> XBUFFER_DETAIL_INLINE bool diff(std::uint32_t id, const R& now, R& prev) {
            char* d = need(4 + XRecordBody<R>::diff_room + kSyncSlack);
            sd_detail::store<std::uint32_t>(d, id);
            char* const e = XRecordBody<R>::put_diff(d + 4, now, prev);
            if (!e) return false;
            q_ = e;
            ++n_;
            return true;
        }
        /// Ends the message (after the last section's end()); returns its length.
        std::size_t finish() noexcept {
            out_->commit(std::size_t(q_ - out_->data()) - out_->size());
            return out_->size();
        }
        /// The same with the head's version written now, for a sender that reads its connection's
        /// state late.
        std::size_t finish(std::uint32_t version) noexcept {
            sd_detail::store<std::uint32_t>(out_->data() + 4, version);
            return finish();
        }

    private:
        template <class Root>
        void start(XSyncOut& out, const Root& root, std::uint32_t version, std::uint8_t flags, const std::uint64_t* stream) {
            static_assert(XRecordBody<Root>::container_count == 0, "xsync: the root record (table 0) has no containers");
            out.clear();
            char* d = out.tail(kSyncHead + 8 + XRecordBody<Root>::whole_body::fixed + kSyncSlack);
            d[0] = 'X'; d[1] = 'S'; d[2] = char(kFormat); d[3] = char(flags);
            sd_detail::store<std::uint32_t>(d + 4, version);
            d += kSyncHead;
            if (stream) { sd_detail::store<std::uint64_t>(d, *stream); d += 8; }
            q_ = XRecordBody<Root>::put_whole(d, root);
            end_ = out.data() + out.capacity();
        }
        static constexpr std::uint32_t code(unsigned table, XSyncKind kind) noexcept { return std::uint32_t(table << 2 | unsigned(kind)); }
        [[noreturn]] XBUFFER_DETAIL_COLD static void too_many() {
            XBUFFER_THROW(std::length_error("xsync: more than 2^24 - 1 ops in one section"));
        }
        // grow is static: the writer's address never leaves it, so its cursor can live
        // in registers.
        XBUFFER_DETAIL_INLINE char* need(std::size_t n) {
            if (std::size_t(end_ - q_) < n) [[unlikely]] {
                char* const old = out_->data();
                const auto used = std::size_t(q_ - old);
                const auto section = sec_ ? std::size_t(sec_ - old) : 0;
                const Span sp = grow(*out_, used, n);
                sec_ = section ? sp.base + section : nullptr;
                q_ = sp.base + used;
                end_ = sp.end;
            }
            return q_;
        }
        struct Span { char* base; char* end; };
        XBUFFER_DETAIL_NOINLINE static Span grow(XSyncOut& out, std::size_t used, std::size_t n) {
            out.commit(used - out.size());
            out.tail(n);
            return {out.data(), out.data() + out.capacity()};
        }
        XSyncOut* out_;
        char* q_ = nullptr;
        char* end_ = nullptr;
        char* sec_ = nullptr;
        std::uint32_t cur_ = 0;
        std::uint32_t n_ = 0;
    };

    class XSyncCursor;
    namespace sd_detail {
        struct SyncAccess;
        inline constexpr std::size_t kLocalOps = 16;
        inline constexpr std::size_t kFilterOps = 64;
        inline constexpr std::size_t seen_capacity(std::size_t operations) noexcept {
            return std::bit_ceil(2 * operations);
        }
        struct SyncOp {
            const char* body;
            std::int64_t handle;
            std::uint32_t id;
            std::uint8_t code;   // table << 2 | kind
        };
    } // namespace sd_detail

    namespace sd_detail {
        class SyncStreamState {
        public:
            bool empty() const noexcept { return !keyed_; }
            std::uint64_t stream() const noexcept { return stream_; }
            std::uint32_t version() const noexcept { return version_; }
            void clear() noexcept { stream_ = 0; version_ = 0; keyed_ = false; }

        private:
            friend struct SyncAccess;
            std::uint64_t stream_ = 0;
            std::uint32_t version_ = 0;
            bool keyed_ = false;
        };

        // Kept, so that applying messages does not allocate once it has grown.
        class SyncScratch {
        public:
            SyncScratch() = default;
            // A copy (made inside a target's callback, say) is not in use.
            SyncScratch(const SyncScratch& other) : stamp_(other.stamp_), ops_(other.ops_), seen_(other.seen_) {}
            SyncScratch& operator=(const SyncScratch& other) {
                if (this != &other) { ops_ = other.ops_; seen_ = other.seen_; stamp_ = other.stamp_; }
                return *this;
            }
            SyncScratch(SyncScratch&& other) noexcept
                : stamp_(other.stamp_), ops_(std::move(other.ops_)), seen_(std::move(other.seen_)) {}
            SyncScratch& operator=(SyncScratch&& other) noexcept {
                if (this != &other) { ops_ = std::move(other.ops_); seen_ = std::move(other.seen_); stamp_ = other.stamp_; }
                return *this;
            }

            void release() noexcept {
                std::vector<SyncOp>().swap(ops_);
                std::vector<std::uint64_t>().swap(seen_);
                stamp_ = 0;
            }

        private:
            friend struct SyncAccess;
            std::uint32_t stamp_ = 0;
            bool in_use_ = false;                  // set and checked with XBUFFER_SYNC_CHECKS
            std::vector<SyncOp> ops_;
            std::vector<std::uint64_t> seen_;      // (stamp << 38) | (table << 32) | id
        };
    } // namespace sd_detail

    /// Receiver side of one XS stream: stream and version of the last message applied, and
    /// the full check's scratch. One cursor per stream, not bound to a target, which may be
    /// at another address for each message.
    class XSyncCursor {
    public:
        /// No key message applied yet, or the last message failed while it was being applied:
        /// only a key message applies.
        bool empty() const noexcept { return state_.empty(); }
        std::uint64_t stream() const noexcept { return state_.stream(); }
        std::uint32_t version() const noexcept { return state_.version(); }
        /// Forget the state: only a key message applies next.
        void clear() noexcept { state_.clear(); }
        void release_scratch() noexcept { scratch_.release(); }

    private:
        friend struct sd_detail::SyncAccess;
        sd_detail::SyncStreamState state_;
        sd_detail::SyncScratch scratch_;
    };

    /// A receiver empties its keyed tables before it applies a key message.
    inline bool is_key(std::string_view msg) noexcept {
        return msg.size() >= kSyncHead && msg[0] == 'X' && msg[1] == 'S' && static_cast<unsigned char>(msg[2]) == kFormat &&
               (static_cast<unsigned char>(msg[3]) & kFlagKey) != 0;
    }
    inline bool is_key(std::span<const std::byte> msg) noexcept {
        return is_key(std::string_view(reinterpret_cast<const char*>(msg.data()), msg.size()));
    }

    /// The free slot an id that enters takes: the one freed last, or the lowest (a heap;
    /// slots stay packed at the front, which keeps a per-client delta of the slots small).
    enum class XSlotReuse : std::uint8_t { last, lowest };

    /// A receiver's id -> slot index for one keyed table (the slot: an element of the
    /// receiver's own vector). Allocates nothing once grown. A target of
    /// XReceiver::apply_sync keeps one per keyed table:
    ///   find<K>(id)     -> slots.find(id)
    ///   enter<K>(id)    -> slots.enter(id, [&](std::int64_t s) { records.resize(s + 1); })   // s == records.size()
    ///   leave<K>(id, h) -> clear the record if the target wants that, then slots.leave(id, h)
    /// and calls clear() before a key message. A target's own find, enter and leave should be
    /// forced inline, as these are.
    template <XSlotReuse Reuse = XSlotReuse::last>
    class XBasicSyncSlots {
    public:
        /// The slot of id, or -1 when id is not held.
        XBUFFER_DETAIL_INLINE std::int64_t find(std::uint32_t id) const noexcept {
            if (cells_.empty()) return -1;
            const Cell& c = cells_[probe(id)];
            return c.slot;   // the empty cell id would take has slot -1
        }

        /// Starts fetching what id's lookup reads first: a receiver that knows a batch of ids
        /// prefetches them all, then looks them up.
        XBUFFER_DETAIL_INLINE void prefetch(std::uint32_t id) const noexcept {
#if defined(__GNUC__) || defined(__clang__)
            if (!cells_.empty()) __builtin_prefetch(&cells_[home(id)]);
#else
            (void)id;
#endif
        }

        /// Gives id a slot and returns it, or -1 when id is held. A free slot is reused first;
        /// else grow(new_slot) is called with the next unused slot so the caller can make room.
        template <class Grow>
        XBUFFER_DETAIL_INLINE std::int64_t enter(std::uint32_t id, Grow&& grow) {
            bool added;
            const std::int64_t s = take(id, static_cast<Grow&&>(grow), added);
            return added ? s : -1;
        }

        /// The slot of id, giving it one as enter does when it is not held (then added is true).
        template <class Grow>
        XBUFFER_DETAIL_INLINE std::int64_t take(std::uint32_t id, Grow&& grow, bool& added) {
            if (count_ >= cells_.size() / 2) [[unlikely]] {
                const std::int64_t held = find(id);
                if (held >= 0) {
                    added = false;
                    return held;
                }
                rehash(count_ + 1);
            }
            Cell& c = cells_[probe(id)];
            if (c.slot >= 0) {
                added = false;
                return c.slot;
            }
            std::int32_t s;
            if (nfree_ != 0) {
                if constexpr (Reuse == XSlotReuse::lowest)
                    std::pop_heap(free_.begin(), free_.begin() + std::ptrdiff_t(nfree_), std::greater<>{});
                s = free_[--nfree_];
            } else {
                // With no explicit holes, slots [0, count_) are held.
                s = std::int32_t(count_);
                if (count_ == used_) {
                    grow(std::int64_t(s));   // may throw: then nothing is given out
                    ++used_;
                }
            }
            c = Cell{id, s};
            ++count_;
            added = true;
            return s;
        }

        /// Removes id, which holds slot; the slot becomes free.
        XBUFFER_DETAIL_INLINE void leave(std::uint32_t id, std::int64_t slot) {
            if (nfree_ == free_.size()) [[unlikely]] grow_free();
            erase(id);
            free_[nfree_++] = std::int32_t(slot);
            if constexpr (Reuse == XSlotReuse::lowest)
                std::push_heap(free_.begin(), free_.begin() + std::ptrdiff_t(nfree_), std::greater<>{});
        }

        /// Holds nothing (before a key message): every slot given out so far is free, size() is
        /// unchanged. The caller clears the records of the slots that were held.
        void clear() {
            if (count_ != 0)
                for (Cell& c : cells_) c.slot = -1;
            // No leave before the next growth allocates (as after reserve()).
            if (free_.size() < std::size_t(used_)) free_.resize(std::size_t(used_));
            nfree_ = 0;
            count_ = 0;
        }

        /// Room for n ids held and n free slots without growing.
        void reserve(std::size_t n) {
            if (n > cells_.size() / 2) rehash(n);
            if (free_.size() < n) free_.resize(n);
        }

        /// Slots given out so far (held or free): the size the caller's records need.
        std::size_t size() const noexcept { return std::size_t(used_); }
        std::size_t count() const noexcept { return count_; }
        std::size_t capacity_bytes() const noexcept {
            return cells_.capacity() * sizeof(Cell) + free_.capacity() * sizeof(std::int32_t);
        }

    private:
        struct Cell {
            std::uint32_t id;
            std::int32_t slot;   // < 0: empty
        };
        std::vector<Cell> cells_;
        // Free slots: the first nfree_ entries (a min-heap for lowest). The size is the
        // capacity: a leave stores into it, no push_back that may not inline.
        std::vector<std::int32_t> free_;
        std::size_t nfree_ = 0;
        std::size_t count_ = 0;
        std::uint32_t used_ = 0;  // high-water mark of the caller's record storage
        unsigned shift_ = 32;

        XBUFFER_DETAIL_INLINE std::size_t home(std::uint32_t id) const noexcept { return std::size_t((id * 0x9E3779B1u) >> shift_); }
        XBUFFER_DETAIL_INLINE std::size_t mask() const noexcept { return cells_.size() - 1; }
        // The cell of id, or the empty cell where it would go.
        XBUFFER_DETAIL_INLINE std::size_t probe(std::uint32_t id) const noexcept {
            std::size_t i = home(id);
            while (cells_[i].id != id && cells_[i].slot >= 0) i = (i + 1) & mask();
            // A stale id in an empty cell may equal id: then the cell is the empty one.
            return i;
        }
        XBUFFER_DETAIL_NOINLINE void grow_free() {
            std::vector<std::int32_t> next(free_.empty() ? 1 : free_.size() * 2);
            std::copy(free_.begin(), free_.end(), next.begin());
            free_.swap(next);
        }
        XBUFFER_DETAIL_NOINLINE void rehash(std::size_t ids) {
            // Cells use nonnegative int32 slots, at most half full: check both limits
            // before doubling or rounding.
            constexpr std::size_t max_slots = std::size_t(std::numeric_limits<std::int32_t>::max()) + 1;
            if (ids > max_slots || ids > std::bit_floor(cells_.max_size()) / 2)
                XBUFFER_THROW(std::length_error("xsync: too many slot ids"));
            const std::size_t n = std::max<std::size_t>(32, std::bit_ceil(2 * ids));
            std::vector<Cell> old(n, Cell{0, -1});
            old.swap(cells_);
            shift_ = 32 - unsigned(std::countr_zero(n));
            for (const Cell& c : old)
                if (c.slot >= 0) cells_[probe(c.id)] = c;
        }
        // Later cells of the run move back, so no tombstones are left.
        XBUFFER_DETAIL_INLINE void erase(std::uint32_t id) noexcept {
            std::size_t i = probe(id);
            for (std::size_t j = (i + 1) & mask(); cells_[j].slot >= 0; j = (j + 1) & mask()) {
                const std::size_t h = home(cells_[j].id);
                // cells_[j] may fill the hole at i unless its home lies in (i, j].
                if (((j - h) & mask()) >= ((j - i) & mask())) {
                    cells_[i] = cells_[j];
                    i = j;
                }
            }
            cells_[i].slot = -1;
            --count_;
        }
    };

    using XSyncSlots = XBasicSyncSlots<XSlotReuse::last>;

    namespace sd_detail {
        template <class Target, unsigned K>
        using sync_record_t = std::tuple_element_t<K, typename Target::tables>;

        template <class Target> inline constexpr unsigned sync_tables = unsigned(std::tuple_size_v<typename Target::tables>);

        inline constexpr const char* kUnknownTable = "shared delta: unknown table";
        inline constexpr const char* kNotHeld = "shared delta: an op on an entry the receiver does not hold";
        inline constexpr const char* kHeld = "shared delta: enter of an entry the receiver already holds";
        inline constexpr const char* kBadKind = "shared delta: invalid op kind for this table";
        inline constexpr const char* kBadBody = "shared delta: a record body does not check";
        inline constexpr const char* kRefused = "shared delta: the receiver could not add an entry";
        inline constexpr const char* kNoRoot = "shared delta: the receiver holds no root record (table 0, id 0)";
        inline constexpr const char* kTwice = "shared delta: an entry appears twice in one message";
        inline constexpr const char* kCut = "shared delta: message ends inside a section";

        template <unsigned N, class F>
        XBUFFER_DETAIL_INLINE const char* sync_switch(unsigned table, F&& f) {
            static_assert(N >= 1 && N <= kSyncTables, "XReceiver::apply_sync: a target has 1 to 64 tables");
#define XBUFFER_SYNC_CASE(k) case k: if constexpr ((k) < N) return f.template operator()<(k)>(); else break;
#define XBUFFER_SYNC_CASE8(k) XBUFFER_SYNC_CASE(k) XBUFFER_SYNC_CASE(k + 1) XBUFFER_SYNC_CASE(k + 2) XBUFFER_SYNC_CASE(k + 3) \
                              XBUFFER_SYNC_CASE(k + 4) XBUFFER_SYNC_CASE(k + 5) XBUFFER_SYNC_CASE(k + 6) XBUFFER_SYNC_CASE(k + 7)
            if constexpr (N <= 8) {
                switch (table) {
                XBUFFER_SYNC_CASE8(0)
                default: break;
                }
            } else {
                switch (table) {
                XBUFFER_SYNC_CASE8(0) XBUFFER_SYNC_CASE8(8) XBUFFER_SYNC_CASE8(16) XBUFFER_SYNC_CASE8(24)
                XBUFFER_SYNC_CASE8(32) XBUFFER_SYNC_CASE8(40) XBUFFER_SYNC_CASE8(48) XBUFFER_SYNC_CASE8(56)
                default: break;
                }
            }
#undef XBUFFER_SYNC_CASE8
#undef XBUFFER_SYNC_CASE
            return kUnknownTable;
        }

        template <unsigned K, class Target>
        XBUFFER_DETAIL_INLINE void sync_applied(Target& t, std::uint32_t id, std::int64_t h) {
            if constexpr (requires { t.template applied<K>(id, h); }) t.template applied<K>(id, h);
        }
        // In a generic lambda over K, Clang and MSVC look members of `t` up in a not-yet-discarded
        // if constexpr branch, refusing a target with only fixed tables; a K-dependent type
        // delays the lookup.
        template <unsigned K, class Target> struct sync_target { using type = Target; };

        struct SyncHead {
            std::uint64_t stream;
            std::uint32_t version;
            std::uint8_t flags;
        };

        struct SyncAccess {
            using vstatus = ::xbuffer::detail::vstatus;

            static SyncStreamState& state(XSyncCursor& cur) noexcept { return cur.state_; }
            static SyncScratch& scratch(XSyncCursor& cur) noexcept { return cur.scratch_; }

#if XBUFFER_SYNC_CHECKS
            struct ScratchUse {
                SyncScratch& s;
                explicit ScratchUse(SyncScratch& scratch) noexcept : s(scratch) { s.in_use_ = true; }
                ~ScratchUse() { s.in_use_ = false; }
                ScratchUse(const ScratchUse&) = delete;
                ScratchUse& operator=(const ScratchUse&) = delete;
            };
#endif

            XBUFFER_DETAIL_COLD static vstatus fail(XErrc code, const char* why) {
                XBUFFER_VFAIL(XException, code, why);
            }
            XBUFFER_DETAIL_COLD static vstatus fail_op(const char* why) {
                return fail(why == kCut ? XErrc::truncated : XErrc::invalid_payload, why);
            }

            template <class Target> static constexpr void check_target() {
                static_assert(!Target::template keyed<0>, "XReceiver::apply_sync: table 0 is the root record, not keyed");
                static_assert(XRecordBody<sync_record_t<Target, 0>>::container_count == 0,
                              "XReceiver::apply_sync: the root record (table 0) has no containers");
            }

            // The head and the stream and version rules against cur, with room for the root
            // (root bytes): where the root starts, or nullptr (head_error() says why).
            XBUFFER_DETAIL_INLINE static const char* head(const char* p, const char* end, const SyncStreamState& cur, SyncHead& h,
                                                        std::size_t root) noexcept {
                if (std::size_t(end - p) < kSyncHead + root || p[0] != 'X' || p[1] != 'S' ||
                    static_cast<unsigned char>(p[2]) != kFormat) return nullptr;
                h.flags = static_cast<std::uint8_t>(p[3]);
                h.version = load<std::uint32_t>(p + 4);
                h.stream = cur.stream_;
                p += kSyncHead;
                if (h.flags != 0) {
                    if (h.flags != kFlagKey || std::size_t(end - p) < 8 + root) return nullptr;
                    h.stream = load<std::uint64_t>(p);
                    p += 8;
                } else if (!cur.keyed_ || h.version != std::uint32_t(cur.version_ + 1)) return nullptr;
                return p;
            }
            XBUFFER_DETAIL_COLD static vstatus head_error(const char* p, const char* end, const SyncStreamState& cur, std::size_t root) {
                const std::size_t n = std::size_t(end - p);
                if (n == 0) return fail(XErrc::truncated, "shared delta: the message is empty");
                if (p[0] != 'X' || (n >= 2 && p[1] != 'S'))
                    return fail(XErrc::bad_magic, p[0] == 'X' && p[1] == 'D'
                                    ? "shared delta: not an XS message: this is a delta of one buffer, use apply_delta"
                                : p[0] == 'X' && p[1] == 'O'
                                    ? "shared delta: not an XS message: this is a whole message, use reload or load"
                                    : "shared delta: not an XS message");
                if (n >= 3 && static_cast<unsigned char>(p[2]) != kFormat)
                    return fail(XErrc::unsupported_version, "shared delta: unsupported XS format (this receiver reads XS 2.0)");
                if (n < kSyncHead) return fail(XErrc::truncated, "shared delta: message shorter than its head");
                const auto flags = static_cast<std::uint8_t>(p[3]);
                if (flags & ~kFlagKey) return fail(XErrc::unsupported_flags, "shared delta: unknown flags");
                if (!(flags & kFlagKey)) {
                    if (!cur.keyed_) return fail(XErrc::delta_base_mismatch, "shared delta: no key message applied (ask for one)");
                    if (load<std::uint32_t>(p + 4) != std::uint32_t(cur.version_ + 1))
                        return fail(XErrc::delta_base_mismatch, "shared delta: version gap (ask for a key message)");
                }
                (void)root;
                return fail(XErrc::truncated, "shared delta: message ends inside its head or root record");
            }

            static void done(SyncStreamState& cur, const SyncHead& h) noexcept {
                cur.stream_ = h.stream;
                cur.version_ = h.version;
                cur.keyed_ = true;
            }

            // Leave for keyed tables, change for fixed ones.
            template <unsigned K, class Target>
            static constexpr unsigned last_kind = Target::template keyed<K> ? unsigned(XSyncKind::leave) : unsigned(XSyncKind::change);

            // XCheck::admit: the head and stream rules, then every section in one pass: tables
            // and kinds, ids looked up, each id once per message. Bodies are the sender's. A
            // message rejected after its head may be partly applied: the cursor is then empty.
            template <class Target>
            static vstatus admit(const char* const begin, const char* const end, SyncStreamState& cur, Target& t) {
                check_target<Target>();
                using R0 = sync_record_t<Target, 0>;
                constexpr std::size_t root = XRecordBody<R0>::whole_body::fixed;
                SyncHead h;
                const char* p = head(begin, end, cur, h, root);
                if (!p) [[unlikely]] return head_error(begin, end, cur, root);
                cur.keyed_ = false;
                {
                    const std::int64_t rh = t.template find<0>(0);
                    if (rh < 0) [[unlikely]] return fail(XErrc::invalid_payload, kNoRoot);
                    p = XRecordBody<R0>::apply_whole(p, t.template record<0>(rh));
                    sync_applied<0>(t, 0, rh);
                }
                while (p != end) {
                    if (end - p < 4) [[unlikely]] return fail_op(kCut);
                    const std::uint32_t w = load<std::uint32_t>(p);
                    p += 4;
                    const unsigned kind = w & 3u;
                    std::uint32_t n = w >> 8;
                    const char* e = sync_switch<sync_tables<Target>>((w >> 2) & 63u, [&]<unsigned K>() XBUFFER_DETAIL_LAMBDA_INLINE -> const char* {
                        if constexpr (K == 0) return kBadKind;
                        else {
                            using R = sync_record_t<Target, K>;
                            if (kind == XSyncKind::change) {
                                for (; n; --n) {
                                    if (end - p < 4) [[unlikely]] return kCut;
                                    const std::uint32_t id = load<std::uint32_t>(p);
                                    const std::int64_t hd = t.template find<K>(id);
                                    if (hd < 0) [[unlikely]] return kNotHeld;
                                    p = XRecordBody<R>::apply_change(p + 4, t.template record<K>(hd));
                                    sync_applied<K>(t, id, hd);
                                }
                                return nullptr;
                            }
                            if (kind == XSyncKind::enter) {
                                for (; n; --n) {
                                    if (end - p < 4) [[unlikely]] return kCut;
                                    const std::uint32_t id = load<std::uint32_t>(p);
                                    std::int64_t hd;
                                    if constexpr (Target::template keyed<K>) {
                                        hd = static_cast<typename sync_target<K, Target>::type&>(t).template enter<K>(id);
                                        if (hd < 0) [[unlikely]] return kRefused;
                                    } else {
                                        hd = t.template find<K>(id);
                                        if (hd < 0) [[unlikely]] return kNotHeld;
                                    }
                                    p = XRecordBody<R>::apply_whole(p + 4, t.template record<K>(hd));
                                    sync_applied<K>(t, id, hd);
                                }
                                return nullptr;
                            }
                            if constexpr (Target::template keyed<K>) {
                                if (kind == XSyncKind::leave) {
                                    if (std::size_t(end - p) / 4 < n) [[unlikely]] return kCut;
                                    for (; n; --n) {
                                        const std::uint32_t id = load<std::uint32_t>(p);
                                        p += 4;
                                        const std::int64_t hd = t.template find<K>(id);
                                        if (hd < 0) [[unlikely]] return kNotHeld;
                                        static_cast<typename sync_target<K, Target>::type&>(t).template leave<K>(id, hd);
                                    }
                                    return nullptr;
                                }
                            }
                            return kBadKind;
                        }
                    });
                    if (e) [[unlikely]] return fail_op(e);
                }
                done(cur, h);
                return ::xbuffer::detail::vok();
            }

            // Entries seen in this message. First 64 ops: a 256-bit stack filter, a set bit
            // compared with earlier ops. Past them: open addressing over (table, id) in the
            // scratch, stamped per message (no clearing).
            struct Seen {
                std::uint64_t filter[4] = {0, 0, 0, 0};
                std::uint64_t* cells = nullptr;
                std::size_t size = 0;
                std::uint64_t mark = 0;
            };
            static constexpr std::uint64_t kSeenKey = (std::uint64_t(1) << 38) - 1;
            static std::uint64_t op_key(const SyncOp& o) noexcept { return std::uint64_t(o.code >> 2) << 32 | o.id; }
            static std::size_t seen_home(std::uint64_t key, std::size_t size) noexcept {
                return std::size_t((key * 0x9E3779B97F4A7C15ull) >> (64 - std::countr_zero(size)));
            }
            // False when it is there already.
            static bool seen_add(Seen& s, std::uint64_t key) noexcept {
                for (std::size_t i = seen_home(key, s.size);; i = (i + 1) & (s.size - 1)) {
                    if ((s.cells[i] & ~kSeenKey) != s.mark) { s.cells[i] = s.mark | key; return true; }
                    if (s.cells[i] == (s.mark | key)) return false;
                }
            }
            // The table for ops 0..n-1 (n >= 64) and their keys in it. section_end: the ops this
            // message can hold up to the end of the current section; bytes: the message's size.
            XBUFFER_DETAIL_NOINLINE static void seen_grow(SyncScratch& scratch, Seen& s, const SyncOp* ops, std::size_t n,
                                                         std::size_t section_end, std::size_t bytes) {
                if (s.size == 0) {
                    if (++scratch.stamp_ == (1u << 26)) {
                        scratch.stamp_ = 1;
                        std::fill(scratch.seen_.begin(), scratch.seen_.end(), std::uint64_t(0));
                    }
                    s.mark = std::uint64_t(scratch.stamp_) << 38;
                }
                // At most half full. When the rest of the section fits in cells of at most twice
                // the message's bytes, one allocation; else the table grows with the checked
                // ops: a section that declares more ops than it holds does not size it.
                std::size_t size = std::max<std::size_t>(scratch.seen_.size(), 256);
                while (size < 2 * (n + 1)) size *= 2;
                if (const std::size_t whole = seen_capacity(section_end); whole > size && whole <= bytes / 4) size = whole;
                if (scratch.seen_.size() < size) scratch.seen_.assign(size, 0);
                s.cells = scratch.seen_.data();
                s.size = scratch.seen_.size();
                for (std::size_t k = 0; k < n; ++k) (void)seen_add(s, op_key(ops[k]));
            }
            // Whether entry key, op n's, is one of ops 0..n-1's; notes it.
            XBUFFER_DETAIL_INLINE static bool seen_before(SyncScratch& scratch, Seen& s, const SyncOp* ops, std::size_t n,
                                                           std::uint64_t key, std::size_t section_end, std::size_t bytes) {
                if (n < kFilterOps) {
                    const unsigned bit = unsigned((key * 0x9E3779B97F4A7C15ull) >> 56);
                    const std::uint64_t m = std::uint64_t(1) << (bit & 63u);
                    if (s.filter[bit >> 6] & m) [[unlikely]] {
                        for (std::size_t k = 0; k < n; ++k)
                            if (op_key(ops[k]) == key) return true;
                    }
                    s.filter[bit >> 6] |= m;
                    return false;
                }
                if (s.size < 2 * (n + 1)) [[unlikely]] seen_grow(scratch, s, ops, n, section_end, bytes);
                return !seen_add(s, key);
            }

            // Consecutive checked operations of one table and kind, even across sections.
            template <unsigned K, class Target>
            XBUFFER_DETAIL_INLINE static const char* apply_run(Target& t, const SyncOp*& first, const SyncOp* last,
                                                              std::uint8_t code) {
                using R = sync_record_t<Target, K>;
                const unsigned kind = code & 3u;
                if (kind == XSyncKind::change) {
                    do {
                        XRecordBody<R>::apply_change(first->body, t.template record<K>(first->handle));
                        sync_applied<K>(t, first->id, first->handle);
                    } while (++first != last && first->code == code);
                } else if (kind == XSyncKind::enter) {
                    do {
                        std::int64_t h = first->handle;
                        if constexpr (Target::template keyed<K>) {
                            h = t.template enter<K>(first->id);
                            if (h < 0) [[unlikely]] return kRefused;
                        }
                        XRecordBody<R>::apply_whole(first->body, t.template record<K>(h));
                        sync_applied<K>(t, first->id, h);
                    } while (++first != last && first->code == code);
                } else if constexpr (Target::template keyed<K>) {
                    do {
                        t.template leave<K>(first->id, first->handle);
                    } while (++first != last && first->code == code);
                } else return kBadKind;
                return nullptr;
            }

            // XCheck::full: head, root and every op checked against the records before any
            // applies. A rejected message changes nothing. A failure while applying (out of
            // storage) leaves earlier ops applied and the cursor empty.
            template <class Target>
            static vstatus full(const char* const begin, const char* const end, SyncStreamState& cur, Target& t, SyncScratch& scratch) {
                check_target<Target>();
#if XBUFFER_SYNC_CHECKS
                if (scratch.in_use_) [[unlikely]]
                    return fail(XErrc::invalid_state, "shared delta: the cursor is in use by another apply (a nested apply needs its own)");
                const ScratchUse in_use(scratch);
#endif
                using R0 = sync_record_t<Target, 0>;
                constexpr std::size_t root = XRecordBody<R0>::whole_body::fixed;
                SyncHead h;
                const char* p = head(begin, end, cur, h, root);
                if (!p) [[unlikely]] return head_error(begin, end, cur, root);
                const std::int64_t rh = t.template find<0>(0);
                if (rh < 0) [[unlikely]] return fail(XErrc::invalid_payload, kNoRoot);
                const char* const root_body = p;
                p = XRecordBody<R0>::check_whole(p, end);
                if (!p) [[unlikely]] return fail(XErrc::invalid_payload, kBadBody);
                // Short deltas need no per-stream scratch.
                SyncOp local[kLocalOps];
                SyncOp* ops = local;
                std::size_t capacity = kLocalOps;
                Seen seen;
                std::size_t n = 0;
                while (p != end) {
                    if (end - p < 4) [[unlikely]] return fail_op(kCut);
                    const std::uint32_t w = load<std::uint32_t>(p);
                    p += 4;
                    const unsigned kind = w & 3u, table = (w >> 2) & 63u;
                    const std::uint32_t count = w >> 8;
                    // Every op takes at least four bytes.
                    if (std::size_t(end - p) / 4 < count) [[unlikely]] return fail_op(kCut);
                    const char* e = sync_switch<sync_tables<Target>>(table, [&]<unsigned K>() XBUFFER_DETAIL_LAMBDA_INLINE -> const char* {
                        if constexpr (K == 0) return kBadKind;
                        else {
                            using R = sync_record_t<Target, K>;
                            if (kind > last_kind<K, Target>) [[unlikely]] return kBadKind;
                            const std::uint8_t code = std::uint8_t(K << 2 | kind);
                            // An op is kept only after its body checks: the section keeps at most
                            // what its bytes can hold.
                            const std::size_t least = 4 + (kind == XSyncKind::change ? sizeof(typename XRecordBody<R>::members::Mask)
                                                         : kind == XSyncKind::enter ? XRecordBody<R>::whole_body::fixed : 0);
                            const std::size_t section_end = n + std::min<std::size_t>(count, std::size_t(end - p) / least);
                            if (section_end > capacity) [[unlikely]] {
                                if (scratch.ops_.size() < section_end)
                                    scratch.ops_.resize(std::max(section_end, std::min(2 * scratch.ops_.size(),
                                                                                       n + std::size_t(end - p) / 4)));
                                if (capacity == kLocalOps) std::copy_n(local, n, scratch.ops_.data());
                                ops = scratch.ops_.data();
                                capacity = scratch.ops_.size();
                            }
                            for (std::uint32_t i = 0; i < count; ++i, ++n) {
                                if (end - p < 4) [[unlikely]] return kCut;
                                const std::uint32_t id = load<std::uint32_t>(p);
                                p += 4;
                                if (seen_before(scratch, seen, ops, n, std::uint64_t(K) << 32 | id, section_end,
                                                std::size_t(end - begin))) [[unlikely]] return kTwice;
                                const std::int64_t hd = t.template find<K>(id);
                                const char* const body = p;
                                if (kind == XSyncKind::change) {
                                    if (hd < 0) [[unlikely]] return kNotHeld;
                                    p = XRecordBody<R>::check_change(p, end);
                                } else if (kind == XSyncKind::enter) {
                                    if (Target::template keyed<K> ? hd >= 0 : hd < 0) [[unlikely]]
                                        return Target::template keyed<K> ? kHeld : kNotHeld;
                                    p = XRecordBody<R>::check_whole(p, end);
                                } else if (hd < 0) [[unlikely]] return kNotHeld;
                                if (!p) [[unlikely]] return kBadBody;
                                ops[n] = SyncOp{body, hd, id, code};
                            }
                            return nullptr;
                        }
                    });
                    if (e) [[unlikely]] return fail_op(e);
                }
                cur.keyed_ = false;
                XRecordBody<R0>::apply_whole(root_body, t.template record<0>(rh));
                sync_applied<0>(t, 0, rh);
                const SyncOp* first = ops;
                const SyncOp* const last = ops + n;
                while (first != last) {
                    const std::uint8_t code = first->code;
                    const char* e = sync_switch<sync_tables<Target>>(code >> 2, [&]<unsigned K>() XBUFFER_DETAIL_LAMBDA_INLINE -> const char* {
                        if constexpr (K == 0) return kBadKind;
                        else return apply_run<K>(t, first, last, code);
                    });
                    if (e) [[unlikely]] return fail(XErrc::invalid_payload, e);
                }
                done(cur, h);
                return ::xbuffer::detail::vok();
            }
        };
    } // namespace sd_detail
} // namespace xbuffer::xsync

#endif // XBUFFER_SHARED_DELTA_HPP
