#ifndef XBUFFER_ARENA_HPP
#define XBUFFER_ARENA_HPP

// The arena: XBufferCore (payload, allocator, free blocks, growth,
// relocation) and the allocator handle XArenaAllocatorBase. Part of
// xbuffer.hpp. Memory model and reuse: docs/USER_GUIDE.md,
// docs/BUFFER_REUSE.md.

#include "xbuffer_config.hpp"
#include "xbuffer_schema.hpp"
#include "xbuffer_admission.hpp"
#include "xbuffer_fixed_string.hpp"
#include <cstddef>
#include <climits>
#include <cstdlib>
#include <compare>
#include <iterator>
#include <concepts>
#include <functional>
#include <cstdint>
#include <span>
#include <type_traits>
#include <string>
#include <string_view>
#include <ostream>
#include <utility>
#include <array>
#include <bit>
#include <vector>
#include <cstring>
#include <algorithm>
#include <limits>
#include <memory>
#if XBUFFER_USE_PMR
#include <memory_resource>
#endif
#include <new>
#include <stdexcept>
#include <exception>
#include <optional>
#include <mutex>
#include <atomic>
#include <map>
#include <unordered_map>
#if defined(__linux__)
#include <cerrno>
#endif
#if defined(XBUFFER_VALIDATION_LAYOUT_STATS)
#include <cstdio>
#include <typeinfo>
#endif
#include "xbuffer_virtual_memory.hpp"

// Platform: 64-bit or 32-bit little-endian with the representation every supported ABI shares
// (x86-64 System V and Windows, AArch64 Linux, Android and Apple, ARMv7, Windows x86): 8-bit
// bytes, one-byte bool, IEEE 754 float and double, each fixed-width scalar aligned to its size.
// A wire type that compiles then has the same bytes everywhere; the image does not depend on
// the pointer width. A big-endian host builds with XBUFFER_PORTABLE=1 (contrib/portable);
// no switch turns the other checks off. Type safety: K0 admission (xbuffer_admission.hpp,
// is_byte_copy_safe_v<T>).
static_assert(sizeof(void*) == 8 || sizeof(void*) == 4,
    "XBuffer requires a 64-bit or 32-bit platform (sizeof(void*) must be 8 or 4)");
static_assert(std::endian::native == std::endian::little || XBUFFER_PORTABLE,
    "XBuffer requires a little-endian platform; a big-endian host builds with XBUFFER_PORTABLE=1 "
    "and converts at the boundary (contrib/portable/README.md)");
static_assert((std::endian::native == std::endian::big) == (XBUFFER_DETAIL_BIG_ENDIAN != 0),
    "XBuffer: the preprocessor and std::endian disagree about the byte order");
static_assert(CHAR_BIT == 8 && sizeof(bool) == 1,
    "XBuffer requires 8-bit bytes and a one-byte bool");
static_assert(std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559,
    "XBuffer requires IEEE 754 float and double");
static_assert(alignof(std::int16_t) == 2 && alignof(std::int32_t) == 4 && alignof(std::int64_t) == 8 &&
              alignof(float) == 4 && alignof(double) == 8,
    "XBuffer requires each fixed-width scalar aligned to its size; i386 System V (Linux x86-32, "
    "Android x86) aligns 8-byte scalars to 4 unless built with -malign-double -msse2 -mfpmath=sse "
    "(docs/BUILD_AND_PLATFORMS.md, 32-bit hosts)");

namespace xbuffer {
#if XBUFFER_USE_PMR
    using XMemoryResource = std::pmr::memory_resource;
    inline XMemoryResource* default_memory_resource() noexcept {
        return std::pmr::new_delete_resource();
    }
#else
    // Minimal polymorphic allocator interface used when std::pmr is disabled
    // (older Apple deployment targets or -DXBUFFER_USE_PMR=0).
    class XMemoryResource {
    public:
        virtual ~XMemoryResource() = default;
        void* allocate(std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) {
            return do_allocate(bytes, alignment);
        }
        void deallocate(void* p, std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) {
            do_deallocate(p, bytes, alignment);
        }
        bool is_equal(const XMemoryResource& other) const noexcept {
            return do_is_equal(other);
        }

    private:
        virtual void* do_allocate(std::size_t bytes, std::size_t alignment) = 0;
        virtual void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) = 0;
        virtual bool do_is_equal(const XMemoryResource& other) const noexcept = 0;
    };

    namespace detail {
        class NewDeleteMemoryResource final : public XMemoryResource {
            void* do_allocate(std::size_t bytes, std::size_t alignment) override {
                if (alignment > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
                    return ::operator new(bytes, std::align_val_t{alignment});
                }
                return ::operator new(bytes);
            }
            void do_deallocate(void* p, std::size_t, std::size_t alignment) override {
                if (alignment > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
                    ::operator delete(p, std::align_val_t{alignment});
                    return;
                }
                ::operator delete(p);
            }
            bool do_is_equal(const XMemoryResource& other) const noexcept override {
                return this == &other;
            }
        };
    } // namespace detail

    inline XMemoryResource* default_memory_resource() noexcept {
        static detail::NewDeleteMemoryResource resource;
        return &resource;
    }
#endif

    template <typename T> struct XVectorCore;

    namespace detail {
        // Big-endian hosts (XBUFFER_PORTABLE) keep images in host order; the
        // few places that compose or split a word of image bytes, or read a
        // string's capacity word (little-endian everywhere), branch on this.
        inline constexpr bool host_big_endian = std::endian::native == std::endian::big;
        constexpr std::uint32_t byteswap32(std::uint32_t v) noexcept {
            return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) | ((v >> 8) & 0x0000FF00u) | (v >> 24);
        }
        constexpr std::uint64_t byteswap64(std::uint64_t v) noexcept {
            return (std::uint64_t(byteswap32(static_cast<std::uint32_t>(v))) << 32) |
                   byteswap32(static_cast<std::uint32_t>(v >> 32));
        }
        // A u32 in little-endian order (the value on a little-endian host).
        constexpr std::uint32_t le32(std::uint32_t v) noexcept { return host_big_endian ? byteswap32(v) : v; }
        // Two u32 that lie one after the other at an 8-aligned offset, as the
        // u64 that reads both.
        constexpr std::uint64_t word_of(std::uint32_t first, std::uint32_t second) noexcept {
            return host_big_endian ? (std::uint64_t(first) << 32) | second : std::uint64_t(first) | (std::uint64_t(second) << 32);
        }
        // The first k (1..7) bytes in memory of a u64, as a mask.
        constexpr std::uint64_t first_bytes_mask(std::size_t k) noexcept {
            return host_big_endian ? ~std::uint64_t(0) << (64u - 8u * k) : ~std::uint64_t(0) >> (64u - 8u * k);
        }

        template<class T> T* begin_dynamic_array(void*, std::size_t) noexcept;
        template<class T> T* rebuild_dynamic_array(void*, std::size_t, std::uint32_t) noexcept;
        template<class T> T* begin_fresh_ordinary_outer(void*) noexcept;
        template<class T> T* begin_relocated_ordinary_outer(T*, const T&) noexcept;
        template<class T> consteval bool shift_relocate_supported();
        template<class T> void shift_rebase_moved(T*, std::size_t, std::int32_t) noexcept;
        template<class T> void empty_vacated_slot(T*) noexcept;
        template<class T> consteval bool settles_vacated_heads();
        template<class T> void zero_implicit_padding(T*) noexcept;
        template<class T> void scrub_implicit_padding(T*) noexcept;
        template<class T> consteval bool subtree_copy_supported();
        template<class T> bool subtree_copy_assign(XVectorCore<T>&, const XVectorCore<T>&);
#if defined(XBUFFER_TEST_HOOKS)
        // Test hooks: a per-thread switch that sends container copy
        // assignment down the element-wise reference path, and counters.
        struct SubtreeCopyStats {
            std::uint64_t whole_hits = 0;        // contiguous source: one memcpy
            std::uint64_t compact_hits = 0;      // any other source: compacted
            std::uint64_t pod_hits = 0;          // trivially copyable element copies
            std::uint64_t whole_skipped_layout = 0; // source not one contiguous range
            std::uint64_t whole_skipped_slack = 0;  // contiguous, spare bytes over the bound
            std::uint64_t fallback_type = 0;     // element type not admitted: element-wise
            std::uint64_t fallback_alloc = 0;    // segment did not fit (XBadAlloc): element-wise
            std::uint64_t whole_retires = 0;     // old content retired as one range
            std::uint64_t piecewise_retires = 0; // old content retired block by block
            std::uint64_t bytes = 0;             // segment bytes of whole and compact copies
        };
        inline thread_local bool subtree_copy_hook_enabled = true;
        inline thread_local SubtreeCopyStats subtree_copy_stats{};
        inline bool subtree_copy_enabled() noexcept { return subtree_copy_hook_enabled; }
#define XBUFFER_DETAIL_SUBTREE_COUNT(field, n) \
        (::xbuffer::detail::subtree_copy_stats.field += (n))
#else
        constexpr bool subtree_copy_enabled() noexcept { return true; }
#define XBUFFER_DETAIL_SUBTREE_COUNT(field, n) ((void)0)
#endif
        struct VerifiedPathsAccess;
        struct DeltaAccess;
        struct ReceiverAccess;
        // Registration is the only registry operation allowed to allocate.
        // One-shot thread-local injection leaves existing owners untouched.
        inline thread_local bool pending_registry_failure = false;
        inline void fail_next_registry_registration() noexcept { pending_registry_failure = true; }
        inline void clear_registry_failures() noexcept { pending_registry_failure = false; }

        // std::malloc as an allocator (the owner record, see owner_identity):
        // it never runs a new_handler.
        template <typename T>
        struct MallocAllocator {
            using value_type = T;
            MallocAllocator() = default;
            template <typename U>
            MallocAllocator(const MallocAllocator<U>&) noexcept {}
            T* allocate(std::size_t n) {
                if (n > std::size_t(-1) / sizeof(T)) XBUFFER_THROW(std::bad_alloc());
                if (void* p = std::malloc(n * sizeof(T))) return static_cast<T*>(p);
                XBUFFER_THROW(std::bad_alloc());
            }
            void deallocate(T* p, std::size_t) noexcept { std::free(p); }
            template <typename U>
            bool operator==(const MallocAllocator<U>&) const noexcept { return true; }
        };

        // Logical host-identity diagnostics; disabled in ordinary production.
        struct OwnerLookupStats {
            std::uint64_t entries = 0, cache_hits = 0, cold_lookups = 0;
            std::uint64_t dead_records = 0, registrations = 0, owner_updates = 0;
            std::uint64_t slow_revalidations = 0, record_object_bytes = 0;
        };
#if defined(XBUFFER_OWNER_LOOKUP_DIAGNOSTICS) && XBUFFER_OWNER_LOOKUP_DIAGNOSTICS
        inline thread_local OwnerLookupStats owner_lookup_stats;
        inline void reset_owner_lookup_stats() noexcept { owner_lookup_stats = {}; }
        inline void owner_lookup_count(std::uint64_t OwnerLookupStats::* field,
                                       std::uint64_t count = 1) noexcept {
            owner_lookup_stats.*field += count;
        }
#else
        inline void owner_lookup_count(std::uint64_t OwnerLookupStats::*,
                                       std::uint64_t = 1) noexcept {}
#endif
    }

    template <typename T, typename Arena>
    class XArenaAllocatorBase {
    public:
        using value_type = T;

        XArenaAllocatorBase() = default;
        explicit XArenaAllocatorBase(Arena* arena) noexcept : arena_(arena) {}

        template <typename U>
        XArenaAllocatorBase(const XArenaAllocatorBase<U, Arena>& other) noexcept
            : arena_(other.arena()) {}

        template <typename U>
        struct rebind {
            using other = XArenaAllocatorBase<U, Arena>;
        };

        T* allocate(std::size_t n) {
            if (!arena_) {
                XBUFFER_THROW(XException(XErrc::invalid_state, "allocator has no arena"));
            }
            if (n > 0x7ffffff8u / sizeof(T)) detail::throw_capacity_exceeded();
            if (n == 0) return nullptr;
            return detail::begin_dynamic_array<T>(
                arena_->allocate_aligned(
                    static_cast<std::uint32_t>(n * sizeof(T)), alignof(T)), n);
        }

        // V2: the block extent is derived from n (as allocated).
        void deallocate(T* ptr, std::size_t n) noexcept {
            if (arena_ && ptr) {
                arena_->deallocate(ptr, static_cast<std::uint32_t>(n * sizeof(T)));
            }
        }

        Arena* arena() const noexcept { return arena_; }

        template <typename U>
        bool operator==(const XArenaAllocatorBase<U, Arena>& other) const noexcept {
            return arena_ == other.arena();
        }

        template <typename U>
        bool operator!=(const XArenaAllocatorBase<U, Arena>& other) const noexcept {
            return !(*this == other);
        }

    private:
        Arena* arena_{};
    };

    template <typename T>
    struct schema_name {
        static constexpr std::string_view value = "";
    };

    template <typename T>
    inline constexpr bool has_schema_name_v = !schema_name<T>::value.empty();

    class XString;
    template <typename T> struct XVectorCore;
    template <typename T> class XSet;
    template <typename K, typename V> class XMap;
    template <typename K, typename V> struct XKeyValue;

    // InPlace (the default): container operations grow the payload up to the
    // edge of its storage (a slot's end, or the maximum in a reservation) and
    // never move it; a proxy operation, grow() or a load that needs more moves
    // a movable slot to a larger one, and a relayout that leaves it under a
    // quarter full to a smaller one. Inside a pin scope a movable slot's
    // payload goes on past the edge, no byte moved, and the scope's end puts it
    // into storage that holds it (XBufferCore::open_window). Explicit: as
    // InPlace, but an operation on plain references never grows the payload
    // (for programs that must catch every growth), and a maximum of at most
    // SLOT_MAX is one pinned slot. Automatic: InPlace in storage of the whole
    // maximum (a pinned slot, or a reservation above SLOT_MAX), so the address
    // never changes. Relocating: it starts in a reservation of twice its
    // first content (a power of two, 64 KiB to 1 MiB: relocating_first_reserve),
    // grows in place inside it, and make_room() / grow() move it to a larger one
    // when full (servers: once, to the whole maximum; phones: 16 MiB on iOS,
    // 64 MiB on Android, then doubling). A move invalidates every pointer into
    // the payload (epoch).
    // (InPlace is 0, so a new buffer's state word is all zeros; edit_quiet
    // relies on the other values.)
    enum class XGrowPolicy : std::uint8_t { InPlace, Automatic, Explicit, Relocating };
    using XBufferPool = detail::VmStoragePool;
    // Storage request of a MaximumCapacity. Auto: the rule of
    // XBufferCore::plan_storage; Pinned: a VM reservation (address stable
    // for life, and no relayout but relayout()'s own); Movable: a slot, or a
    // throw where the rule gives none.
    enum class XStorage { Auto, Pinned, Movable };
    // Storage an owner is on. A MovableSlot moves to a larger slot when an
    // operation needs more room (a proxy operation, grow(), a reload, a send
    // that makes room for the free directory, the end of a pin scope that grew
    // past the slot); Vm and PinnedSlot move only under the Relocating policy.
    enum class XStorageKind { Vm, PinnedSlot, MovableSlot };
    using XSlotStorageStats = detail::SlotStorageStats;




    namespace fixed_detail {
        struct StableEraseOwnerWitness;
        struct allocator_ref;
    }

    class XBufferCore;

    namespace detail {
        // The root type of a buffer whose message type is known only at run
        // time (xbuffer_runtime_root.hpp). The receive, save and delta
        // templates take it as T; what they read from T they then read from
        // the buffer, a RuntimeBuffer (root_schema_hash<T>(core) and the like,
        // xbuffer_schema_hash.hpp). Never constructed: it names the root's
        // first byte.
        struct RuntimeRoot {
            explicit RuntimeRoot(fixed_detail::allocator_ref) noexcept;
        };
        template <typename T>
        inline constexpr bool runtime_root_v = std::is_same_v<std::remove_cv_t<T>, RuntimeRoot>;
        class RuntimeBuffer;
        std::uint64_t runtime_schema_hash(const XBufferCore& core) noexcept;
        std::uint64_t runtime_root_type_id(const XBufferCore& core) noexcept;
        std::uint32_t runtime_root_bytes(const XBufferCore& core) noexcept;
    }
    template <>
    struct schema_name<detail::RuntimeRoot> {
        static constexpr std::string_view value = "xbuffer::detail::RuntimeRoot";
    };
    namespace detail {
        // What a write needs of a layout that makes its room (at the maximum,
        // or instead of longer storage): a block of `block` bytes for the
        // string or container whose head is at payload offset `head` (0: none),
        // and `extra` bytes at the end of the image.
        struct GrowthRequest {
            std::size_t head, block, extra;
        };
        // XUntypedBuffer::relayout_growing() through a root key
        // (xbuffer_buffer.hpp): null for a type relayout<T>() does not take.
        template <class T>
        XErrc relayout_root(XBufferCore& core, const GrowthRequest& request) noexcept;
        using RelayoutRoot = XErrc (*)(XBufferCore& core, const GrowthRequest& request) noexcept;
        template <class T>
        constexpr RelayoutRoot relayout_of() noexcept;
        // Gives every head of the root's copy the distance it has there
        // (xbuffer_buffer.hpp).
        struct SplitCopy;
        using MergeHeads = void (*)(const SplitCopy& copy) noexcept;
        template <class T>
        constexpr MergeHeads merge_of() noexcept;
    }
#if defined(XBUFFER_STRESS_RELOCATE)
    namespace detail {
        // Stress mode (test builds): written over storage the library
        // stopped using, so a stale plain reference reads garbage at once.
        inline constexpr unsigned char stress_poison_byte = 0xDB;

        // Storage a payload moved out of: its whole pages become inaccessible,
        // the rest is poisoned, and it stays reserved for 32 more moves (so
        // the next buffer does not reuse the addresses).
        class StressGraveyard {
        public:
            static void bury(VirtualMemoryStorage&& old) noexcept {
                if (!old.data()) return;
                Grave grave;
                grave.storage = std::move(old);
                seal(grave);
                std::lock_guard<std::mutex> lock(state().mutex);
                auto& graves = state().graves;
                if (graves.size() >= limit) {
                    unseal(graves.front());
                    graves.erase(graves.begin());   // released here
                }
                XBUFFER_TRY {
                    graves.push_back(std::move(grave));
                } XBUFFER_CATCH(...) {
                    unseal(grave);
                }
            }

        private:
            static constexpr std::size_t limit = 32;
            struct Grave {
                VirtualMemoryStorage storage;
                char* lo = nullptr;
                std::size_t bytes = 0;
            };
            struct State {
                std::mutex mutex;
                std::vector<Grave> graves;
            };
            // Never destroyed: graves may outlive every other static.
            static State& state() noexcept {
                static State* s = new State;
                return *s;
            }
            static void seal(Grave& grave) noexcept {
                auto& st = grave.storage;
                char* const data = st.data();
                const std::size_t used = (std::max)(st.size(), st.accessible_bytes());
                const std::size_t page = st.page_size() ? st.page_size() : 4096u;
                const auto region = reinterpret_cast<std::uintptr_t>(data) - VirtualMemoryStorage::host_header;
                const auto end = reinterpret_cast<std::uintptr_t>(data) + st.accessible_bytes();
                const auto lo = (region + page - 1) & ~std::uintptr_t(page - 1);
                const auto hi = end & ~std::uintptr_t(page - 1);
                if (st.size() != 0) std::memset(data, stress_poison_byte, (std::min)(st.size(), used));
#if !defined(_WIN32)
                if (hi > lo && ::mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_NONE) == 0) {
                    grave.lo = reinterpret_cast<char*>(lo);
                    grave.bytes = hi - lo;
                }
#endif
            }
            static void unseal(Grave& grave) noexcept {
#if !defined(_WIN32)
                if (grave.bytes) (void)::mprotect(grave.lo, grave.bytes, PROT_READ | PROT_WRITE);
#endif
                grave.bytes = 0;
            }
        };
    }
#endif
    namespace detail {
        // A payload lineage's control block. Proxies (XRef) keep a pointer to
        // it and copies of `base` and `version`; one compare of the version
        // tells them the payload is where they saw it. The version is even
        // while the lineage lives and grows by 2 per move; it is odd once the
        // buffer is gone or its content was replaced (reload, reset,
        // clone_into). A version below `birth` is an earlier lineage of the
        // block. Blocks are never freed (a type-stable pool), and a block
        // follows its content through XUntypedBuffer moves and swaps. One
        // cache line each: a proxy access reads version and base, a write
        // also the hooks byte, an allocating one sticky and core.
        struct alignas(64) XCtl {
            static constexpr std::uint64_t no_version = ~std::uint64_t{0};  // no proxy holds it
            std::uint64_t version = 1;
            // `version` while the lineage lives and no hook is on, else
            // no_version: a proxy whose version equals it may write without
            // testing the hooks (one compare, as a read). Kept by settle().
            std::uint64_t plain_version = no_version;
            char* base = nullptr;
            std::uint64_t birth = 0;
            // The version when this buffer took the block: proxies from it
            // to `birth` are this buffer's earlier content (stale_of_live).
            std::uint64_t acquired = 0;
            XBufferCore* core = nullptr;
            std::uint32_t borrow = 0;      // open pin scopes (read/edit)
            XErrc sticky = XErrc::ok;      // the first failure (fail-soft)
            // What a proxy write must do besides writing (0: nothing). It
            // shares the version's cache line, so a proxy tests it without
            // reading the buffer. Kept by XBufferCore::sync_hooks. Not a
            // character type: a store through a proxy (an int, say) then
            // cannot change it, so a loop of proxy writes tests it once.
            std::uint16_t hooks = 0;
            XCtl* link = nullptr;          // the next free block, in the pool

            static constexpr std::uint16_t hook_touch = 1;  // the buffer keeps a touch log
            static constexpr std::uint16_t hook_tx = 2;     // a transaction saves before writes

            // After a change of version or hooks.
            void settle() noexcept { plain_version = !(version & 1u) && hooks == 0 ? version : no_version; }
        };
        static_assert(sizeof(XCtl) == 64, "XCtl: one cache line");

        // The sentence of this thread's last recorded failure that had one of
        // its own, and whose it is: the block, its lineage, the code. Written
        // only by a failure (XBufferCore::record_in).
        struct FailureText {
            const XCtl* ctl = nullptr;
            std::uint64_t birth = 0;
            XErrc code = XErrc::ok;
            char text[200] = {};
        };
        inline FailureText& failure_text() noexcept {
            static thread_local FailureText last;
            return last;
        }

        // Free control blocks: a list of each thread, up to 4 KiB, in front of
        // a global one, with the rules of SlotSlab's thread caches. Blocks
        // are never returned to the system: stale proxies still read them.
        class XCtlPool {
        public:
            // A control block for a new lineage: even version, birth = version.
            static XCtl* acquire() {
                XCtl* ctl;
                if (cache_available()) [[likely]] {
                    auto& cache = thread_cache();
                    if (!cache.head) [[unlikely]] cache.refill();
                    ctl = cache.head;
                    if (ctl) {
                        cache.head = ctl->link;
                        --cache.count;
                    }
                } else {
                    ctl = take(1).first;
                }
                if (!ctl) return nullptr;
                ctl->link = nullptr;
                ctl->version = (ctl->version | 1u) + 1u;
                ctl->birth = ctl->version;
                ctl->acquired = ctl->version;
                ctl->borrow = 0;
                ctl->sticky = XErrc::ok;
                ctl->hooks = 0;
                ctl->settle();
                return ctl;
            }
            // The lineage ends: every proxy of it becomes stale.
            static void release(XCtl* ctl) noexcept {
                ctl->version |= 1u;
                ctl->base = nullptr;
                ctl->core = nullptr;
                ctl->hooks = 0;
                ctl->settle();
                if (!cache_available()) [[unlikely]] {
                    ctl->link = nullptr;
                    give(ctl);
                    return;
                }
                auto& cache = thread_cache();
                ctl->link = cache.head;
                cache.head = ctl;
                if (++cache.count > batch) [[unlikely]] cache.keep(batch / 2u);
            }
            // This thread's free blocks go to the global list.
            static void trim() noexcept {
                if (cache_available()) thread_cache().keep(0);
            }

        private:
            static constexpr unsigned batch = 4096 / sizeof(XCtl);
            // Linked blocks, the last one's link null.
            struct Chain {
                XCtl* first = nullptr;
                XCtl* last = nullptr;
                unsigned count = 0;
            };
            struct State {
                std::mutex mutex;
                XCtl* free = nullptr;
            };
            struct ThreadCache {
                XCtl* head = nullptr;
                unsigned count = 0;
                // (An allocation in take() may have run a handler that uses
                // buffers itself: the list need not be empty any more.)
                XBUFFER_DETAIL_NOINLINE void refill() {
                    const Chain more = take(batch / 2u);
                    if (!more.first) return;
                    more.last->link = head;
                    head = more.first;
                    count += more.count;
                }
                // Gives back all but the n blocks freed last.
                XBUFFER_DETAIL_NOINLINE void keep(unsigned n) noexcept {
                    if (count <= n) return;
                    count = n;
                    XCtl** end = &head;
                    for (; n != 0; --n) end = &(*end)->link;
                    give(std::exchange(*end, nullptr));
                }
                ~ThreadCache() {
                    cache_available() = false;
                    keep(0);
                }
            };
            // As SlotSlab's: the flag outlives the cache, so late thread and
            // static destructors use the global list.
            static bool& cache_available() noexcept {
#if XBUFFER_THREAD_CACHES
                static thread_local bool available = true;
#else
                static bool available = false; // never set: see XBUFFER_THREAD_CACHES
#endif
                return available;
            }
            static ThreadCache& thread_cache() noexcept {
                static thread_local ThreadCache cache;
                return cache;
            }
            static State& global() noexcept {
                alignas(State) static unsigned char storage[sizeof(State)];
                static State* state = ::new (static_cast<void*>(storage)) State;
                return *state;
            }
            static void give(XCtl* first) noexcept {
                XCtl* last = first;
                while (last->link) last = last->link;
                auto& state = global();
                std::lock_guard<std::mutex> lock(state.mutex);
                last->link = state.free;
                state.free = first;
            }
            // 1 to n blocks of the global list, which grows by 4 KiB when it
            // is empty; none when there is no memory for that.
            static Chain take(unsigned n) {
                auto& state = global();
                for (;;) {
                    {
                        std::lock_guard<std::mutex> lock(state.mutex);
                        if (state.free) {
                            Chain chain{state.free, state.free, 1};
                            for (; chain.count < n && chain.last->link; ++chain.count) chain.last = chain.last->link;
                            state.free = std::exchange(chain.last->link, nullptr);
                            return chain;
                        }
                    }
                    if (!grow()) return {};
                }
            }
            // Not under the lock: an allocation handler may use buffers.
            static bool grow() noexcept {
                auto* const blocks = static_cast<XCtl*>(
                    ::operator new(batch * sizeof(XCtl), std::align_val_t{alignof(XCtl)}, std::nothrow));
                if (!blocks) return false;
                for (unsigned i = 0; i < batch; ++i) {
                    ::new (static_cast<void*>(blocks + i)) XCtl;
                    blocks[i].link = i + 1u < batch ? blocks + i + 1u : nullptr;
                }
                give(blocks);
                return true;
            }
        };

#if XBUFFER_USE_CHECK
        // XBUFFER_USE_CHECK: which thread is inside an operation that keeps
        // the buffer in use (holder: its token, 0 for none) and how deeply
        // (written by the holder only). The claim stays with the buffer object
        // it was made on, which is where it is released; a move or swap leaves
        // both objects' claims in place.
        inline std::uintptr_t thread_token() noexcept {
            static thread_local const char tag = 0;
            return reinterpret_cast<std::uintptr_t>(&tag);
        }
        [[noreturn]] XBUFFER_DETAIL_COLD inline void thread_check_failed(const char* what) noexcept {
            const std::string message = std::string("XBUFFER_USE_CHECK: ") + what +
                " on a buffer that another thread is using (an edit(), read() or build() scope, a proxy batch "
                "or allocating write, a delta or a touch is running there); a buffer is used by one thread at "
                "a time (USER_GUIDE 3.6)";
            fatal(XErrc::borrowed, message.c_str());
        }
        // The borrow checks (XBorrowedWire): `what` changes the buffer, or a
        // scope or a borrow ends, against borrow_wire()'s rule.
        [[noreturn]] XBUFFER_DETAIL_COLD inline void borrow_check_failed(
            const char* what, const char* problem, const char* rule = " (borrow_wire(), USER_GUIDE 4.6)") noexcept {
            const std::string message = std::string("XBUFFER_USE_CHECK: ") + what + problem + rule;
            fatal(XErrc::borrowed, message.c_str());
        }
        struct ThreadGate;
        // A read() through a const buffer, listed by its thread. Any number of
        // threads may be in one; nothing may change the buffer meanwhile.
        struct ReadHold {
            const ThreadGate& gate;
            ReadHold* const outer;
            static ReadHold*& top() noexcept {
                static thread_local ReadHold* innermost = nullptr;
                return innermost;
            }
            explicit ReadHold(const ThreadGate& g) noexcept;
            ~ReadHold();
            ReadHold(const ReadHold&) = delete;
            ReadHold& operator=(const ReadHold&) = delete;
        };
        struct ThreadGate {
            // A claim whose end may outlive the buffer object: a proxy batch
            // follows the content when its f moves the buffer elsewhere, and
            // the object it started on may be destroyed meanwhile. The gate
            // lists these (the holder's thread only) and its destructor
            // detaches them. pin_enter made the claim; this ends it.
            struct Exit {
                ThreadGate* gate;
                Exit* next;
                explicit Exit(ThreadGate& g) noexcept : gate(&g), next(g.exits) { g.exits = this; }
                ~Exit() {
                    if (!gate) return;
                    Exit** link = &gate->exits;
                    while (*link != this) link = &(*link)->next;
                    *link = next;
                    gate->scope_end("a proxy batch");
                    gate->leave();
                }
                Exit(const Exit&) = delete;
                Exit& operator=(const Exit&) = delete;
            };

            std::atomic<std::uintptr_t> holder{0};
            std::uint32_t depth = 0;
            mutable std::atomic<std::uint32_t> readers{0};  // the open ReadHolds, of all threads
            // The XBorrowedWire objects of this buffer (BorrowHold). They stay
            // with the object: moving the content away is refused while it
            // is not zero.
            std::uint32_t borrows = 0;
            Exit* exits = nullptr;

            ThreadGate() noexcept = default;
            ~ThreadGate() {
                for (Exit* e = exits; e; e = e->next) e->gate = nullptr;
            }
            // A new object starts unclaimed; an assigned one keeps its own claim.
            ThreadGate(const ThreadGate&) noexcept {}
            ThreadGate& operator=(const ThreadGate&) noexcept { return *this; }

            // Sequentially consistent, as in ReadHold: each side makes its own
            // claim before it looks for the other's, so one of them sees both.
            void enter(const char* what) noexcept {
                const std::uintptr_t me = thread_token();
                std::uintptr_t seen = 0;
                if ((!holder.compare_exchange_strong(seen, me) && seen != me) || others_read())
                    thread_check_failed(what);
                ++depth;
            }
            void leave() noexcept {
                if (depth == 0) return;
                if (--depth == 0) holder.store(0, std::memory_order_release);
            }
            void use(const char* what) const noexcept {
                read(what);
                if (others_read()) thread_check_failed(what);
            }
            // A read() through a const buffer: beside others of its kind only.
            void read(const char* what) const noexcept {
                const std::uintptr_t seen = holder.load();
                if (seen != 0 && seen != thread_token()) thread_check_failed(what);
            }
            bool others_read() const noexcept {
                std::uint32_t own = 0;
                for (const ReadHold* h = ReadHold::top(); h; h = h->outer) own += &h->gate == this;
                return readers.load() != own;
            }
            // `what` is about to change the buffer.
            void change(const char* what) const noexcept {
                if (readers.load() != 0) [[unlikely]]
                    borrow_check_failed(what, " while a read() through a const XBuffer runs on it; what it reads could "
                                              "move or go away; do this after it returns", " (USER_GUIDE 3.6)");
                if (borrows != 0) [[unlikely]]
                    borrow_check_failed(what, " while an XBorrowedWire of the buffer exists; the buffer must not "
                                              "change before every XBorrowedWire of it is destroyed");
            }
            // An edit(), build() or transact() or a batch (`what`) ends. None opens
            // while a borrow exists, so one that exists now was made in it.
            void scope_end(const char* what) const noexcept {
                if (borrows != 0) [[unlikely]]
                    borrow_check_failed(what, " ended while an XBorrowedWire made inside it still exists; destroy it "
                                              "before the scope ends");
            }
        };
        inline ReadHold::ReadHold(const ThreadGate& g) noexcept : gate(g), outer(top()) {
            top() = this;
            gate.readers.fetch_add(1);
            gate.read("a read() through a const XBuffer");
        }
        inline ReadHold::~ReadHold() {
            gate.readers.fetch_sub(1);
            top() = outer;
        }
        // What one XBorrowedWire holds in a checked build: its place in the
        // gate's count and the content as it was borrowed. The digest is over
        // the buffer's image also when the wire is a saved copy: the caller's
        // string may be gone before the XBorrowedWire, the buffer may not.
        struct SplitMap;
        class BorrowHold {
        public:
            BorrowHold() noexcept = default;
            // `bytes`: the used part of the image, a multiple of 8. `split`:
            // where the parts of a split buffer lie (as long as its scope is
            // open, and it does not close or grow before this ends).
            BorrowHold(ThreadGate& gate, const char* image, std::size_t bytes, const SplitMap* split) noexcept
                : gate_(&gate), image_(image), bytes_(bytes), split_(split), digest_(digest()) {
                ++gate.borrows;
            }
            BorrowHold(const BorrowHold& other) noexcept
                : gate_(other.gate_), image_(other.image_), bytes_(other.bytes_), split_(other.split_),
                  digest_(other.digest_) {
                if (gate_) ++gate_->borrows;
            }
            BorrowHold(BorrowHold&& other) noexcept
                : gate_(std::exchange(other.gate_, nullptr)), image_(other.image_), bytes_(other.bytes_),
                  split_(other.split_), digest_(other.digest_) {}
            BorrowHold& operator=(BorrowHold other) noexcept {
                std::swap(gate_, other.gate_);
                std::swap(image_, other.image_);
                std::swap(bytes_, other.bytes_);
                std::swap(split_, other.split_);
                std::swap(digest_, other.digest_);
                return *this;
            }
            ~BorrowHold() {
                if (!gate_) return;
                gate_->use("the end of an XBorrowedWire");
                if (digest() != digest_)
                    borrow_check_failed("the borrowed content changed", " while its XBorrowedWire existed (a write "
                                        "through a plain reference, or a proxy write that allocates nothing); the "
                                        "wire that was sent may hold a mix of old and new bytes");
                --gate_->borrows;
            }

        private:
            std::uint64_t digest() const noexcept;

            ThreadGate* gate_ = nullptr;
            const char* image_ = nullptr;
            std::size_t bytes_ = 0;
            const SplitMap* split_ = nullptr;
            std::uint64_t digest_ = 0;
        };
        // Holds the buffer for one operation (XBUFFER_DETAIL_THREAD_HOLD).
        struct ThreadHold {
            ThreadGate& gate;
            ThreadHold(ThreadGate& g, const char* what) noexcept : gate(g) { gate.enter(what); }
            ~ThreadHold() { gate.leave(); }
            ThreadHold(const ThreadHold&) = delete;
            ThreadHold& operator=(const ThreadHold&) = delete;
        };
#endif
// Holds `core` (an XBufferCore) for the rest of the enclosing block, as `what`
// (XBUFFER_USE_CHECK); expands to nothing without the check.
#if XBUFFER_USE_CHECK
#  define XBUFFER_DETAIL_THREAD_HOLD(core, what) \
    const ::xbuffer::detail::ThreadHold xbuffer_thread_hold_((core).thread_gate(), what)
#  define XBUFFER_DETAIL_READ_HOLD(core) const ::xbuffer::detail::ReadHold xbuffer_read_hold_((core).thread_gate())
#else
#  define XBUFFER_DETAIL_READ_HOLD(core) static_cast<void>(0)
#  define XBUFFER_DETAIL_THREAD_HOLD(core, what) static_cast<void>(0)
#endif
// The single checks on `core` (XBufferCore::thread_enter, thread_leave,
// thread_use). Without the check they expand to nothing, so release code is
// compiled from the same statements as before the check existed.
#if XBUFFER_USE_CHECK
#  define XBUFFER_DETAIL_THREAD_ENTER(core, what) (core).thread_enter(what)
#  define XBUFFER_DETAIL_THREAD_LEAVE(core) (core).thread_leave()
#  define XBUFFER_DETAIL_THREAD_USE(core, what) (core).thread_use(what)
#else
#  define XBUFFER_DETAIL_THREAD_ENTER(core, what) static_cast<void>(0)
#  define XBUFFER_DETAIL_THREAD_LEAVE(core) static_cast<void>(0)
#  define XBUFFER_DETAIL_THREAD_USE(core, what) static_cast<void>(0)
#endif
// The borrow checks on `core`: XBUFFER_DETAIL_CHANGE at every entry that
// changes the buffer (all but read(), proxy reads, the saves, clone and
// clone_into as the source, borrow_wire and the queries), and
// XBUFFER_DETAIL_SCOPE_END where an edit(), build() or transact() closes.
#if XBUFFER_USE_CHECK
#  define XBUFFER_DETAIL_CHANGE(core, what) (core).borrow_change(what)
#  define XBUFFER_DETAIL_SCOPE_END(core, what) (core).borrow_scope_end(what)
#else
#  define XBUFFER_DETAIL_CHANGE(core, what) static_cast<void>(0)
#  define XBUFFER_DETAIL_SCOPE_END(core, what) static_cast<void>(0)
#endif

        // A delta sender's touch marks: touch, touch_set and the allocator's own
        // writes (read by xbuffer_delta.hpp). A buffer keeps one once a delta from
        // it paired with a baseline; each delta ends a period. The ranges touched in
        // the current period are listed as runs in touch order (a touch inside or at
        // the end of the last run extends it), up to run_capacity. Per-block stamps
        // (the period of a 64-byte block's last touch) are kept only when the list
        // is not enough: two baselines pair, or the period overflows the list. Three
        // levels above them (group 1 KiB, region 64 KiB, span 4 MiB) hold the latest
        // stamp and which children carry it, so the only baseline's next delta
        // follows the bits down: a few compares per touched group, not one per KiB.
        struct DeltaTouchRun {
            std::uint32_t at;     // image offset
            std::uint32_t bytes;  // nonzero
        };
        struct DeltaTouchGroup {
            std::uint32_t latest;       // the latest stamp of the group's blocks
            std::uint32_t latest_bits;  // bit k: block k of the group carries it
        };
        struct DeltaTouchLevel {        // a region or a span
            std::uint64_t latest_bits;  // bit k: its group (region) k carries `latest`
            std::uint32_t latest;       // the latest stamp of its groups (regions)
            std::uint32_t unused;
        };
        // Where the image offsets of a split buffer lie (XBufferCore::Split).
        // An address counts from the slot's payload: below slot_end it is the
        // image offset; from parts[k].begin on, where window k's first block
        // starts, it is parts[k].shift past it. No block lies between.
        struct SplitMap {
            static constexpr unsigned capacity = 12;
            struct Part {
                std::uint32_t begin, shift;
                std::uint32_t from() const noexcept { return begin - shift; }  // its first block's image offset
            };
            std::uint32_t slot_end = 0;
            unsigned count = 0;
            Part parts[capacity];

            // The image offset of the block byte (or the end of the blocks) at `at`.
            std::uint32_t operator()(std::uint32_t at) const noexcept {
                for (unsigned k = count; k-- != 0;)
                    if (at >= parts[k].begin) return at - parts[k].shift;
                return at;
            }
            // Turns [at, at + bytes) into the image's range; false when it
            // does not lie in one part.
            bool range(std::uint32_t& at, std::uint32_t bytes) const noexcept {
                const std::uint32_t image = (*this)(at);
                const std::uint32_t shift = at - image;
                std::uint32_t end = 0xFFFFFFFFu;
                if (shift == 0) end = slot_end;
                else for (unsigned k = 0; k + 1 < count; ++k)
                    if (parts[k].shift == shift) end = parts[k + 1].from();
                if (image > end || bytes > end - image) return false;
                at = image;
                return true;
            }
        };
#if XBUFFER_USE_CHECK
        // Every step is a bijection of the state, so a change inside one
        // 8-byte word always changes the result.
        inline std::uint64_t BorrowHold::digest() const noexcept {
            std::uint64_t h = bytes_;
            const unsigned parts = split_ ? split_->count : 0u;
            std::size_t at = 0;
            for (unsigned k = 0;; ++k) {
                // The slot's blocks, then each window's: up to the next part.
                const std::size_t end = k == parts ? bytes_
                    : split_->parts[k].from() + (k == 0 ? 0u : split_->parts[k - 1u].shift);
                for (; at + 8 <= end; at += 8) {
                    std::uint64_t word;
                    std::memcpy(&word, image_ + at, 8);
                    h = (h ^ word) * 0x9E3779B97F4A7C15ull;
                    h ^= h >> 32;
                }
                if (k == parts) return h;
                at = split_->parts[k].begin;
            }
        }
#endif
        // The parts of a split buffer copied to `to`, where the heads still
        // hold their distances in the parts (RootKey::merge).
        struct SplitCopy {
            const char* base;
            char* to;
            const SplitMap& map;

            std::uint32_t place(const void* p) const noexcept {
                return map(static_cast<std::uint32_t>(static_cast<const char*>(p) - base));
            }
            // The copy of the head at `head`, whose block is at `data`.
            void set_head(const void* head, const void* data) const noexcept {
                const std::uint32_t at = place(head);
                const auto delta = static_cast<std::int32_t>(place(data) - at);
                std::memcpy(to + at, &delta, sizeof(delta));
            }
        };
        struct alignas(64) DeltaTouchLog {
            static constexpr std::uint32_t run_capacity = 25;  // the fields below and the runs: four lines
            static constexpr std::size_t block = 64;            // the bytes one stamp stands for
            static constexpr std::size_t group = 16;            // blocks per entry of `groups`
            static constexpr std::size_t region = 64;           // groups per entry of `regions`
            static constexpr std::size_t span = 64;             // regions per entry of `spans`
            static constexpr std::uint32_t no_dir = 0xFFFFFFFFu;
            static constexpr std::uint8_t mode_list = 0, mode_crowded = 1, mode_overflow = 2;
            // Nonzero while the list holds every touch since the last delta of
            // the only pairing baseline (an XDeltaRecord::touches one), mixed
            // with the epoch and root type: that delta is the listed runs, one
            // compare.
            std::uint64_t token = 0;
            std::uint32_t listed = 0;     // runs in `runs`
            std::uint32_t now = 1;        // the current period
            // How this period's touches are kept: mode_list, mode_crowded
            // (the list filled and was joined: a touch that misses the last
            // run tries the few before it) or mode_overflow (more runs than
            // the list holds: stamped).
            std::uint8_t mode = 0;
            bool shared = false;          // several baselines pair: every touch is stamped
            bool lost = false;            // a touch could not be recorded
            bool slow = false;            // crowded, overflow, shared, a copy to fetch or split: add takes add_slow
            // The free directory whose bytes (and the header's free_dir and
            // free_bytes) the allocator recorded in this period (no_dir: none).
            std::uint32_t dir_at = no_dir;
            // The copy of the only pairing baseline (0: none, or several): a
            // touched range's first line of it is prefetched for the next
            // delta (a hint, never dereferenced).
            std::uintptr_t copy = 0;
            std::uint64_t epoch = 0;      // the buffer content (epoch) the marks describe
            std::uint64_t id = 0;         // changes when the log starts over
            const void* owner = nullptr;  // the baseline that paired last
            DeltaTouchRun runs[run_capacity];
            std::uint32_t stamps_from = 0xFFFFFFFFu;  // stamps hold every touch of the periods from this one
            std::vector<std::uint32_t> stamps;
            std::vector<DeltaTouchGroup> groups;    // per `group` blocks
            std::vector<DeltaTouchLevel> regions;   // per `region` groups
            std::vector<DeltaTouchLevel> spans;     // per `span` regions
            // The buffer is split: touches come with the places its blocks
            // have in the parts, and are recorded as image offsets.
            const SplitMap* split = nullptr;

            // Records a touch of image bytes [at, at + bytes) (bytes > 0).
            // Below: the allocator's, which may end where the last run
            // starts (a pop loop frees its blocks in reverse).
            template <bool Below = false>
            XBUFFER_DETAIL_INLINE void add(std::uint32_t at, std::uint32_t bytes) noexcept {
                const std::uint32_t n = listed;
                if (!slow && n < run_capacity) [[likely]] {
                    list<Below>(n, at, bytes);
                    return;
                }
                add_slow<Below>(at, bytes);
            }
            // Into the list of n < run_capacity runs: a touch that starts
            // inside the last run or at its end (Below: or ends inside it or
            // at its start) joins it.
            template <bool Below = false>
            XBUFFER_DETAIL_INLINE void list(std::uint32_t n, std::uint32_t at, std::uint32_t bytes) noexcept {
                if (n == 0 || !into_last<Below>(n, at, bytes)) {
                    runs[n] = DeltaTouchRun{at, bytes};
                    listed = n + 1;
                }
            }
            // The touch joins the last of n != 0 runs if it meets it.
            template <bool Below = false>
            XBUFFER_DETAIL_INLINE bool into_last(std::uint32_t n, std::uint32_t at, std::uint32_t bytes) noexcept {
                DeltaTouchRun& last = runs[n - 1];
                if (at - last.at <= last.bytes) {  // (at >= last.at)
                    if (at + bytes - last.at > last.bytes) last.bytes = at + bytes - last.at;
                    return true;
                }
                if (Below && last.at - at <= bytes) {  // (at < last.at)
                    if (last.at + last.bytes - at > bytes) bytes = last.at + last.bytes - at;
                    last = DeltaTouchRun{at, bytes};
                    return true;
                }
                return false;
            }
            // [at, at + bytes) overlaps run r or ends or starts at its edge.
            static bool meets(const DeltaTouchRun& r, std::uint32_t at, std::uint32_t bytes) noexcept {
                return at - r.at <= r.bytes || r.at - at <= bytes;
            }
            // Run r grows to cover [at, at + bytes) (and the bytes between).
            static void unite(DeltaTouchRun& r, std::uint32_t at, std::uint32_t bytes) noexcept {
                const std::uint64_t end = (std::max)(std::uint64_t(r.at) + r.bytes, std::uint64_t(at) + bytes);
                if (at < r.at) r.at = at;
                r.bytes = static_cast<std::uint32_t>(end - r.at);
            }
            // add() when the list is full or overflowed, stamps are
            // kept, the list is crowded, or the baseline copy is prefetched.
            template <bool Below = false>
            XBUFFER_DETAIL_NOINLINE void add_slow(std::uint32_t at, std::uint32_t bytes) noexcept {
                if (split && !split->range(at, bytes)) [[unlikely]] return lose();
                if (copy) XBUFFER_DETAIL_PREFETCH_WITH_MSVC(reinterpret_cast<const char*>(copy + at), 1);
                if (mode == mode_list) {
                    const std::uint32_t n = listed;
                    if (n < run_capacity) {
                        list<Below>(n, at, bytes);
                    } else if (into_last<Below>(n, at, bytes)) {
                    } else if (join()) {
                        list(listed, at, bytes);
                    } else {
                        overflow_list();  // stamps the list; this touch below
                    }
                } else if (mode == mode_crowded) {
                    return add_crowded(at, bytes);
                }
                if (mode == mode_overflow || shared) stamp(at, bytes);
            }
            // add_slow to a crowded list: a touch that meets one of the last
            // few runs joins it. An empty list is a new period (a delta took
            // the list: next_listed_period), which starts uncrowded.
            static constexpr std::uint32_t recent_runs = 5;
            XBUFFER_DETAIL_NOINLINE void add_crowded(std::uint32_t at, std::uint32_t bytes) noexcept {
                const std::uint32_t n = listed, stop = n > recent_runs ? n - recent_runs : 0u;
                if (n == 0) {
                    mode = mode_list;
                    settle();
                }
                for (std::uint32_t k = n; k > stop;) {
                    --k;
                    if (meets(runs[k], at, bytes)) {
                        unite(runs[k], at, bytes);
                        if (shared) stamp(at, bytes);
                        return;
                    }
                }
                if (n < run_capacity) {
                    runs[n] = DeltaTouchRun{at, bytes};
                    listed = n + 1;
                } else if (join()) {
                    list(listed, at, bytes);
                } else {
                    overflow_list();  // stamps the list; this touch below
                }
                if (mode == mode_overflow || shared) stamp(at, bytes);
            }
            // The full list with each run joined to a run kept before it that
            // it overlaps or comes less than a block from (the untouched bytes
            // between are what the receiver holds; stamps would send their
            // blocks whole). A run is tried against the last few kept runs
            // first: an operation that writes a head, an element and a block
            // in turn (a vector's append or pop of a record with a string)
            // lists them interleaved, and they fold back into one run each.
            // If that leaves too many, the kept runs are sorted and neighbors
            // joined. The list is crowded for the rest of the period: later
            // touches try the last few runs too, so it rarely fills again.
            // False when under a quarter of the list would be free: it then
            // overflows, so joins stay rare.
            XBUFFER_DETAIL_NOINLINE bool join() noexcept {
                constexpr std::uint32_t keep = run_capacity - run_capacity / 4;
                std::uint32_t w = 1;
                for (std::uint32_t i = 1; i < run_capacity; ++i) {
                    const DeltaTouchRun r = runs[i];
                    const std::uint32_t stop = w > recent_runs ? w - recent_runs : 0u;
                    std::uint32_t k = w;
                    while (k > stop && !nearby(runs[k - 1], r)) --k;
                    if (k > stop) unite(runs[k - 1], r.at, r.bytes);
                    else runs[w++] = r;
                }
                if (w > keep) {
                    // In touch order, which is mostly by offset: insertion sort.
                    for (std::uint32_t i = 1; i < w; ++i) {
                        if (runs[i - 1].at <= runs[i].at) continue;
                        const DeltaTouchRun x = runs[i];
                        std::uint32_t j = i;
                        for (; j > 0 && runs[j - 1].at > x.at; --j) runs[j] = runs[j - 1];
                        runs[j] = x;
                    }
                    std::uint32_t m = 1;
                    for (std::uint32_t i = 1; i < w; ++i) {
                        if (nearby(runs[m - 1], runs[i])) unite(runs[m - 1], runs[i].at, runs[i].bytes);
                        else runs[m++] = runs[i];
                    }
                    w = m;
                }
                listed = w;
                mode = mode_crowded;
                slow = true;
                return w <= keep;
            }
            // Runs a and b overlap or lie less than a block apart.
            static bool nearby(const DeltaTouchRun& a, const DeltaTouchRun& b) noexcept {
                return std::uint64_t(b.at) < std::uint64_t(a.at) + a.bytes + block &&
                       std::uint64_t(a.at) < std::uint64_t(b.at) + b.bytes + block;
            }
            // slow after overflow, shared, copy or split changed.
            void settle() noexcept { slow = mode != mode_list || shared || copy != 0 || split != nullptr; }
            // The list holds no more: its runs go into the stamps, and so
            // does every later touch of the period.
            XBUFFER_DETAIL_NOINLINE void overflow_list() noexcept {
                mode = mode_overflow;
                slow = true;
                token = 0;
                stamp_list();
            }
            // The listed runs into the stamps: from now on this period's
            // touches are all stamped.
            void stamp_list() noexcept {
                for (std::uint32_t k = 0; k < listed; ++k) stamp(runs[k].at, runs[k].bytes);
                stamps_from = (std::min)(stamps_from, now);
            }
            XBUFFER_DETAIL_NOINLINE void stamp(std::uint32_t at, std::uint32_t bytes) noexcept {
                const std::size_t first = at / block, last = (std::size_t(at) + bytes - 1u) / block;
                if (last >= stamps.size() && !reserve(last)) [[unlikely]]
                    return;
                const std::uint32_t t = now;
                std::uint32_t* const s = stamps.data();
                for (std::size_t i = first; i <= last; ++i) s[i] = t;
                constexpr std::uint32_t all = (std::uint32_t(1) << group) - 1u;
                const std::size_t g0 = first / group, g1 = last / group;
                const std::uint32_t from_first = all & (all << (first % group));
                const std::uint32_t to_last = (std::uint32_t(2) << (last % group)) - 1u;
                if (g0 == g1) [[likely]]
                    return mark(g0, from_first & to_last);
                mark(g0, from_first);
                for (std::size_t g = g0 + 1u; g < g1; ++g) mark(g, all);
                mark(g1, to_last);
            }
            // Group g's blocks `bits` were stamped now: update the latest
            // stamp and bits of the group, its region and its span. A level
            // already stamped now has the bit.
            void mark(std::size_t g, std::uint32_t bits) noexcept {
                const std::uint32_t t = now;
                DeltaTouchGroup& gr = groups.data()[g];
                if (gr.latest == t) {
                    gr.latest_bits |= bits;
                    return;
                }
                gr.latest = t;
                gr.latest_bits = bits;
                DeltaTouchLevel& r = regions.data()[g / region];
                const std::uint64_t group_bit = std::uint64_t(1) << (g % region);
                if (r.latest == t) {
                    r.latest_bits |= group_bit;
                    return;
                }
                r.latest = t;
                r.latest_bits = group_bit;
                DeltaTouchLevel& sp = spans.data()[g / region / span];
                const std::uint64_t region_bit = std::uint64_t(1) << (g / region % span);
                if (sp.latest == t) {
                    sp.latest_bits |= region_bit;
                    return;
                }
                sp.latest = t;
                sp.latest_bits = region_bit;
            }
            // Calls f(first, last) for each run of blocks below `end` stamped
            // after `since`, in order. Spans, regions and groups not stamped
            // since are skipped whole; one whose latest stamp is since + 1
            // names its stamped children in its bits.
            template <typename F>
            void for_each_stamped(std::size_t end, std::uint32_t since, F&& f) const {
                if (end == 0) return;
                const std::uint32_t* const s = stamps.data();
                const DeltaTouchGroup* const gs = groups.data();
                const DeltaTouchLevel* const rs = regions.data();
                const DeltaTouchLevel* const ss = spans.data();
                const std::size_t group_end = (end - 1u) / group + 1u, region_end = (group_end - 1u) / region + 1u;
                const std::size_t span_end = (region_end - 1u) / span + 1u;
                std::size_t first = 0, last = 0;  // the run so far (none: first == last)
                const auto put = [&](std::size_t k) {
                    if (k == last && first != last) {
                        ++last;
                        return;
                    }
                    if (first != last) f(first, last);
                    first = k;
                    last = k + 1u;
                };
                // A level's bits stamped since: those carrying the latest stamp
                // when it is since + 1, else all.
                const auto since_bits = [since](std::uint32_t latest, auto bits) {
                    return latest - 1u == since ? bits : ~decltype(bits)(0);
                };
                for (std::size_t t = 0; t < span_end; ++t) {
                    if (ss[t].latest <= since) continue;
                    for (std::uint64_t rm = since_bits(ss[t].latest, ss[t].latest_bits); rm != 0; rm &= rm - 1u) {
                        const std::size_t r = t * span + std::size_t(std::countr_zero(rm));
                        if (r >= region_end) break;
                        if (rs[r].latest <= since) continue;
                        for (std::uint64_t gm = since_bits(rs[r].latest, rs[r].latest_bits); gm != 0; gm &= gm - 1u) {
                            const std::size_t g = r * region + std::size_t(std::countr_zero(gm));
                            if (g >= group_end) break;
                            if (gs[g].latest <= since) continue;
                            if (gs[g].latest - 1u == since) {
                                for (std::uint32_t bm = gs[g].latest_bits; bm != 0; bm &= bm - 1u) {
                                    const std::size_t k = g * group + std::size_t(std::countr_zero(bm));
                                    if (k >= end) break;
                                    put(k);
                                }
                            } else {
                                for (std::size_t k = g * group, stop = (std::min)(k + group, end); k < stop; ++k)
                                    if (s[k] > since) put(k);
                            }
                        }
                    }
                }
                if (first != last) f(first, last);
            }
            // Room in the stamps for block `last` (and every block below
            // `used`); false (the log lost a touch) when there is none.
            bool reserve(std::size_t last, std::size_t used = 0) noexcept {
                if (stamps.size() > last && stamps.size() * block >= used) return true;
                XBUFFER_TRY {
                    const std::size_t blocks = (std::max)(last + 1u, (used + block - 1u) / block);
                    if (stamps.size() < blocks) {
                        // The levels above first: the stamps' size says
                        // they are all there.
                        const std::size_t group_count = (blocks + group - 1u) / group;
                        const std::size_t region_count = (group_count + region - 1u) / region;
                        spans.resize((region_count + span - 1u) / span, DeltaTouchLevel{0u, 0u, 0u});
                        regions.resize(region_count, DeltaTouchLevel{0u, 0u, 0u});
                        groups.resize(group_count, DeltaTouchGroup{0u, 0u});
                        stamps.resize(blocks, 0u);
                    }
                } XBUFFER_CATCH(const std::bad_alloc&) {
                    lose();
                    return false;
                }
                return true;
            }
            // A touch could not be recorded: the next delta compares
            // everything (from a touches baseline: a key delta).
            void lose() noexcept {
                lost = true;
                token = 0;
            }
            // Starts over for buffer content `content_epoch`, as log `new_id`:
            // the baselines that paired before compare everything next.
            void restart(std::uint64_t content_epoch, std::uint64_t new_id) noexcept {
                token = 0;
                listed = 0;
                now = 1;
                shared = lost = false;
                slow = split != nullptr;
                mode = mode_list;
                dir_at = no_dir;
                copy = 0;
                epoch = content_epoch;
                id = new_id;
                owner = nullptr;
                stamps_from = 0xFFFFFFFFu;
                stamps.clear();  // regrown with zeros when stamps are needed
                groups.clear();
                regions.clear();
                spans.clear();
            }
            // A delta from the buffer ends the period: the next one lists
            // what is touched from now on.
            void next_period() noexcept {
                listed = 0;
                mode = mode_list;
                dir_at = no_dir;
                settle();
            }
            // next_period while the log's token is set: the list held every
            // touch, alone (no overflow, not shared, no copy: slow is off
            // unless the list was crowded, which the next add ends).
            void next_listed_period() noexcept {
                listed = 0;
                dir_at = no_dir;
            }
        };

        // prefault() fallback: an atomic "or 0" on one byte per page of [p,
        // p + n), so each page takes one write fault and keeps its bytes.
        // The 0 comes from a volatile: Clang turns "or" with a constant 0
        // into a load and drops it (a load maps no writable page).
        inline volatile unsigned char touch_operand = 0;
        inline void touch_pages(char* p, std::size_t n) noexcept {
            if (p == nullptr || n == 0) return;
            const std::size_t page = SlotSlab::page_size();
            const unsigned char zero = touch_operand;
            const auto a = reinterpret_cast<std::uintptr_t>(p);
            std::size_t off = 0;
            while (off < n) {
                std::atomic_ref<unsigned char>(*reinterpret_cast<unsigned char*>(p + off))
                    .fetch_or(zero, std::memory_order_relaxed);
                off = ((a + off) & ~std::uintptr_t(page - 1)) + page - a;
            }
        }

        // A proxy transaction's undo log (XUntypedBuffer::transact). Before a
        // write inside the transaction, each 64-byte block of the image it
        // writes below the used size the transaction started at is saved,
        // once: a bit per block says so, and the blocks with a bit are the
        // commit's write set. A rollback copies the saved bytes back and
        // clears the bytes from the starting used size on (no content was
        // there). The 40-byte header and the in-band free directory, which
        // the allocator rewrites without hooks, are copied whole at the
        // start. A relayout inside the transaction keeps the whole image once
        // instead; later writes are not saved. Room for every block is
        // reserved at the start, so a save never allocates and never fails.
        // One log per thread, kept between transactions (released when its
        // reservation passes keep_max).
        struct TxLog {
            static constexpr std::size_t keep_max = std::size_t(64) << 20;
            // Flipped in the touch log's token for the transaction: an epoch
            // never reaches this bit, so no baseline's token can match.
            static constexpr std::uint64_t token_flip = std::uint64_t(1) << 62;
            struct Saved {
                std::uint32_t at, bytes;  // image bytes [at, at + bytes), copied in order
            };
            const void* owner = nullptr;  // the buffer in a transaction (null: none)
            std::uint64_t token = 0;      // the touch log's token before the transaction
            bool heap = false;            // made for one transaction (the thread's was busy)
            std::uint32_t start_used = 0;
            std::uint32_t hi_used = 0;    // the largest used size a relayout left behind
            std::uint32_t limit = 0;      // writes below it are saved (0 after an image)
            bool grew = false;            // the storage got longer while a layout would have paid
            bool image_taken = false;
            bool free_table_lost = false;
            bool free_state = false;      // the allocator wrote the free state (header words, directory)
            char* bytes = nullptr;        // saved bytes, in save order
            std::size_t bytes_cap = 0, bytes_n = 0;
            Saved* saved = nullptr;
            std::size_t saved_cap = 0, saved_n = 0;
            std::uint64_t* bits = nullptr;  // one bit per block; zero between transactions
            std::size_t bits_cap = 0;
            std::uint32_t reserved = 0;   // the used size the arrays have room for
            std::uint32_t* dirty = nullptr;  // the words of bits that hold a bit
            std::size_t dirty_cap = 0, dirty_n = 0;
            char* dir = nullptr;          // the free directory as it was
            std::uint32_t dir_cap = 0, dir_at = 0, dir_len = 0;
            char* image = nullptr;        // the image before a relayout
            std::size_t image_cap = 0;
            std::uint32_t image_used = 0;
            alignas(8) char header[40] = {};

            TxLog() = default;
            TxLog(const TxLog&) = delete;
            TxLog& operator=(const TxLog&) = delete;
            ~TxLog() { release(); }

            void release() noexcept {
                std::free(bytes);
                std::free(saved);
                std::free(bits);
                std::free(dirty);
                std::free(dir);
                std::free(image);
                bytes = nullptr;
                saved = nullptr;
                bits = nullptr;
                dirty = nullptr;
                dir = nullptr;
                image = nullptr;
                bytes_cap = saved_cap = bits_cap = dirty_cap = image_cap = 0;
                dir_cap = 0;
                reserved = 0;
            }
            // Room for saving every block below `used` and for a directory
            // of `dir_bytes`: false when the host allocator refuses.
            XBUFFER_DETAIL_INLINE bool reserve(std::uint32_t used, std::uint32_t dir_bytes) noexcept {
                if (used <= reserved && dir_bytes <= dir_cap) [[likely]] return true;
                return reserve_slow(used, dir_bytes);
            }
            XBUFFER_DETAIL_NOINLINE bool reserve_slow(std::uint32_t used, std::uint32_t dir_bytes) noexcept {
                const std::size_t blocks = (std::size_t(used) + 63u) >> 6;
                const std::size_t words = (blocks + 63u) >> 6;
                if (!grow(bytes, bytes_cap, used, 1u) || !grow(saved, saved_cap, blocks, sizeof(Saved)) ||
                    !grow(dirty, dirty_cap, words, sizeof(std::uint32_t)) || !grow(dir, dir_cap, dir_bytes, 1u))
                    return false;
                if (words > bits_cap) {
                    auto* const next = static_cast<std::uint64_t*>(std::realloc(bits, words * sizeof(std::uint64_t)));
                    if (!next) return false;
                    std::memset(next + bits_cap, 0, (words - bits_cap) * sizeof(std::uint64_t));
                    bits = next;
                    bits_cap = words;
                }
                reserved = used;
                return true;
            }
            template <class P, class N>
            static bool grow(P*& p, N& cap, std::size_t need, std::size_t unit) noexcept {
                if (need <= cap) return true;
                const std::size_t want = (std::max)(need, std::size_t(cap) + cap / 2u);
                auto* const next = static_cast<P*>(std::realloc(p, want * unit));
                if (!next) return false;
                p = next;
                cap = static_cast<N>(want);
                return true;
            }

            XBUFFER_DETAIL_INLINE bool saved_block(std::size_t b) const noexcept {
                return (bits[b >> 6] >> (b & 63u)) & 1u;
            }
            // Before writing image bytes [at, at + n): the blocks below the
            // limit not saved yet.
            XBUFFER_DETAIL_INLINE void save(const char* base, std::size_t at, std::size_t n) noexcept {
                if (at >= limit || n == 0) return;
                const std::size_t end = n > limit - at ? limit : at + n;
                const std::size_t b0 = at >> 6, b1 = (end - 1u) >> 6;
                if (b0 == b1) [[likely]] {
                    if (!saved_block(b0)) save_one(base, b0);
                    return;
                }
                if (b1 == b0 + 1u) {  // a small range across a block boundary
                    if (!saved_block(b0)) save_one(base, b0);
                    if (!saved_block(b1)) save_one(base, b1);
                    return;
                }
                save_blocks(base, b0, b1);
            }
            // One block not saved yet (the common write): its bit, its
            // bytes, joined to the last entry when it follows it.
            XBUFFER_DETAIL_INLINE void save_one(const char* base, std::size_t b) noexcept {
                const std::size_t w = b >> 6;
                if (bits[w] == 0) dirty[dirty_n++] = static_cast<std::uint32_t>(w);
                bits[w] |= std::uint64_t(1) << (b & 63u);
                const std::uint32_t from = static_cast<std::uint32_t>(b << 6);
                if (start_used - from >= 64u) [[likely]] {
                    std::memcpy(bytes + bytes_n, base + from, 64);
                    append(from, 64u);
                } else {
                    std::memcpy(bytes + bytes_n, base + from, start_used - from);
                    append(from, start_used - from);
                }
            }
            XBUFFER_DETAIL_INLINE void append(std::uint32_t from, std::uint32_t n) noexcept {
                bytes_n += n;
                if (saved_n != 0 && saved[saved_n - 1].at + saved[saved_n - 1].bytes == from) {
                    saved[saved_n - 1].bytes += n;
                    return;
                }
                saved[saved_n++] = Saved{from, n};
            }
            // Before the allocator writes a block and the free state.
            XBUFFER_DETAIL_INLINE void save_free(const char* base, std::size_t at, std::size_t n) noexcept {
                free_state = true;
                save(base, at, n);
            }
            // Each run of blocks in [b0, b1] not saved yet: one copy.
            XBUFFER_DETAIL_NOINLINE void save_blocks(const char* base, std::size_t b0, std::size_t b1) noexcept {
                std::size_t b = b0;
                while (b <= b1) {
                    b = next_block(b, b1, false);  // the first unsaved one
                    if (b > b1) return;
                    const std::size_t e = next_block(b, b1, true);  // one past the run
                    mark(b, e);
                    const std::uint32_t from = static_cast<std::uint32_t>(b << 6);
                    const std::uint32_t to = static_cast<std::uint32_t>((std::min)(e << 6, std::size_t(start_used)));
                    std::memcpy(bytes + bytes_n, base + from, to - from);
                    append(from, to - from);
                    b = e;
                }
            }
            // The first block in [b, last] whose bit is `bit`, or last + 1.
            std::size_t next_block(std::size_t b, std::size_t last, bool bit) const noexcept {
                while (b <= last) {
                    std::uint64_t w = bits[b >> 6];
                    if (!bit) w = ~w;
                    w >>= (b & 63u);
                    if (w != 0) return (std::min)(b + static_cast<std::size_t>(std::countr_zero(w)), last + 1u);
                    b = (b | 63u) + 1u;
                }
                return last + 1u;
            }
            // Marks blocks [b, e).
            void mark(std::size_t b, std::size_t e) noexcept {
                while (b < e) {
                    const std::size_t w = b >> 6;
                    const std::size_t stop = (std::min)(e, (w + 1u) << 6);
                    const unsigned lo = static_cast<unsigned>(b & 63u);
                    const unsigned count = static_cast<unsigned>(stop - b);
                    const std::uint64_t m = (count == 64u ? ~std::uint64_t(0) : ((std::uint64_t(1) << count) - 1u)) << lo;
                    if (bits[w] == 0) dirty[dirty_n++] = static_cast<std::uint32_t>(w);
                    bits[w] |= m;
                    b = stop;
                }
            }
            // The bits of the last transaction, cleared.
            void clear_bits() noexcept {
                for (std::size_t i = 0; i < dirty_n; ++i) bits[dirty[i]] = 0;
                dirty_n = 0;
            }
            // The write set in order: the dirty words, sorted.
            void sort_dirty() noexcept {
                if (dirty_n <= 32u) {
                    for (std::size_t i = 1; i < dirty_n; ++i) {
                        const std::uint32_t x = dirty[i];
                        std::size_t j = i;
                        for (; j > 0 && dirty[j - 1] > x; --j) dirty[j] = dirty[j - 1];
                        dirty[j] = x;
                    }
                } else {
                    std::sort(dirty, dirty + dirty_n);
                }
            }
        };
    }

    class XBufferCore {
        struct Split;  // a split buffer's state (open_window)

    public:
        using size_type = std::size_t;

        // The image header (wire 3.0): the payload's first 40 bytes, the
        // same in memory and on the wire (docs/WIRE_FORMAT.md); the root
        // follows at 40. Blocks have no headers: 8-byte aligned, a multiple
        // of 8 long, extent derived from the owning head (allocate_block).
        struct alignas(8) arena_header {
            std::uint64_t magic = 0;          // image_magic: 'X' 'O' major minor, then the header size (40)
            std::uint64_t schema_hash = 0;    // fingerprint of the root type (0 while none is bound)
            std::uint64_t root_type_id = 0;
            std::uint32_t used_end = 0;       // bytes of the image, this header included
            std::uint32_t extent_count = 0;   // 0: an image is dense (a sparse wire's extent count)
            std::uint32_t free_dir = 0;       // in-band allocator: the directory's offset (0: no free block)
            std::uint32_t free_bytes = 0;     // bytes of the free blocks, the directory not counted

            void* allocate_aligned(std::uint32_t bytes, std::size_t alignment) {
                return owner().allocate_block(block_size(bytes), alignment);
            }

            // ptr is a live block of old_bytes. Only the tail block grows,
            // within capacity; failure changes nothing.
            bool try_expand(void* ptr, std::uint32_t old_bytes, std::uint32_t new_bytes) {
                return owner().try_expand_block(ptr, block_size(old_bytes), block_size(new_bytes)) != nullptr;
            }

            // ptr must identify a live block of exactly `bytes` (as allocated).
            void deallocate(void* ptr, std::uint32_t bytes) noexcept {
                if (auto* core = XBufferCore::owner_from_arena_noexcept(this))
                    core->retire_block(ptr, block_size(bytes));
            }

            static constexpr std::uint32_t block_size(std::uint32_t bytes) noexcept {
                return bytes == 0 ? 8u : (bytes + 7u) & ~7u;
            }

        private:
            XBufferCore& owner() {
                return XBufferCore::owner_from_arena(this);
            }
        };

        XBufferCore() = default;
        ~XBufferCore() {
            XBUFFER_DETAIL_THREAD_USE(*this, "the buffer's destruction");
            XBUFFER_DETAIL_CHANGE(*this, "the buffer's destruction");
            retire_ctl();
            unregister_registry();
            // The storage goes back to its slot or pool next. A settled owner
            // dirtied only [0, tail_clean_from()) (N2), so the next owner
            // clears only that much.
            if (const ZeroTail tail = settled_zero_tail(); tail.base)
                buffer_.note_clean_tail_for_release(tail.used_end);
        }

        XBufferCore(const XBufferCore&) = delete;
        XBufferCore& operator=(const XBufferCore&) = delete;

        XBufferCore(XBufferCore&& other) noexcept {
            move_from(std::move(other));
        }

        XBufferCore& operator=(XBufferCore&& other) noexcept {
            if (this != &other) move_from(std::move(other));
            return *this;
        }

        static constexpr std::size_t GROWTH_HEADROOM = 16;
        static constexpr std::size_t MIN_RESERVE = 64ULL * 1024;
        static constexpr std::size_t MAX_RESERVE = 256ULL * 1024 * 1024;
        // Offsets and relative heads are 32-bit: a larger maximum fails
        // at once (capacity_exceeded).
        static constexpr std::size_t MAX_PAYLOAD = 0x7ffffff8u;

#ifdef XBUFFER_DEFAULT_MAXIMUM_CAPACITY
        static constexpr std::size_t DEFAULT_MAXIMUM_CAPACITY = XBUFFER_DEFAULT_MAXIMUM_CAPACITY;
#else
        // 32-bit hosts: 16 MiB, a quarter, for their 4 GiB of address space.
        static constexpr std::size_t DEFAULT_MAXIMUM_CAPACITY = (sizeof(void*) == 8 ? 64ULL : 16ULL) * 1024 * 1024;
#endif
        static_assert(DEFAULT_MAXIMUM_CAPACITY >= sizeof(arena_header) &&
                      DEFAULT_MAXIMUM_CAPACITY <= MAX_PAYLOAD);

        struct MaximumCapacity {
            size_type value;
            XGrowPolicy growth = XGrowPolicy::InPlace;
            XBufferPool pool{};
            XStorage storage = XStorage::Auto;
            // Relocating only: the first reservation, the 64-byte host
            // header included (0: relocating_first_reserve). A type kept in
            // tens of thousands of small buffers can start at a few KiB (a
            // power of two up to 1 MiB is a slot).
            size_type reserve = 0;

            MaximumCapacity with_growth(XGrowPolicy policy) const noexcept {
                auto result = *this;
                result.growth = policy;
                return result;
            }
            MaximumCapacity with_pool(const XBufferPool& shared_pool) const noexcept {
                auto result = *this;
                result.pool = shared_pool;
                return result;
            }
            MaximumCapacity with_storage(XStorage request) const noexcept {
                auto result = *this;
                result.storage = request;
                return result;
            }
            MaximumCapacity with_reserve(size_type bytes) const noexcept {
                auto result = *this;
                result.reserve = bytes;
                return result;
            }
        };
        // Largest payload a slot holds (0: slots disabled at build time).
        static constexpr size_type SLOT_MAX = detail::SlotGeometry::max_payload;
        static MaximumCapacity maximum_capacity(size_type bytes) noexcept { return {bytes}; }
        size_type maximum_capacity() const noexcept {
            return split() ? split_state()->home.maximum_capacity : buffer_.maximum_capacity();
        }
        // The largest default first reservation of a relocating buffer: a
        // 1 MiB slot's payload.
        static constexpr size_type RELOCATING_RESERVE = detail::SlotGeometry::relocating_payload;
        // The smallest: a 64 KiB slot's payload.
        static constexpr size_type RELOCATING_RESERVE_MIN = (size_type(64) << 10) - detail::SlotGeometry::header_bytes;
        // A relocating buffer's first reservation for `bytes` of first
        // content without with_reserve: a slot of twice the content
        // rounded up to a power of two, 64 KiB to 1 MiB, less its 64-byte
        // header. Small buffers take few page-table pages; doubling keeps
        // moves rare.
        static constexpr size_type relocating_first_reserve(size_type bytes) noexcept {
            constexpr size_type largest = detail::SlotGeometry::relocating_slot_bytes;
            if (bytes >= largest / 2) return RELOCATING_RESERVE;
            const size_type slot = std::bit_ceil(std::max<size_type>(2 * bytes, size_type(64) << 10));
            return slot >= largest ? RELOCATING_RESERVE : slot - detail::SlotGeometry::header_bytes;
        }
        // Where a full first reservation moves: 0 = a reservation of the
        // whole maximum (one move); else that many bytes, then doubling.
        static constexpr size_type RELOCATE_STEP = XBUFFER_RELOCATE_STEP_BYTES;
        // A relocating buffer that may grow to `maximum` (default: the
        // format limit, 2 GiB - 8).
        static MaximumCapacity relocating(size_type maximum = MAX_PAYLOAD) noexcept {
            return MaximumCapacity{maximum, XGrowPolicy::Relocating, {}, XStorage::Auto, 0};
        }
        XGrowPolicy growth_policy() const noexcept { return packed_.growth_policy; }
        // Automatic growth runs inside container operations, where the payload
        // must not move: a movable slot switched to Automatic first moves to
        // storage of the whole maximum (pinned from then on), invalidating
        // pointers like grow(); XBadAlloc on failure, nothing changed. Leaving
        // Relocating for Automatic likewise moves a reservation smaller than
        // the maximum. Inside a transaction nothing changes and invalid_state
        // is recorded (it rolls back).
        void set_growth_policy(XGrowPolicy policy) {
            if (tx_) [[unlikely]] return record_error(XErrc::invalid_state);
            XBUFFER_DETAIL_CHANGE(*this, "set_growth_policy()");
            if (policy == XGrowPolicy::Relocating && buffer_.pool().enabled())
                XBUFFER_THROW(XException(XErrc::invalid_argument,
                    "XGrowPolicy::Relocating needs storage without a pool"));
            if (policy == XGrowPolicy::Automatic &&
                (buffer_.movable() || buffer_.reservation_limit() < buffer_.maximum_capacity())) {
                const auto previous = packed_.growth_policy;
                packed_.growth_policy = XGrowPolicy::Automatic;
                if (!replace_storage(buffer_.size(), true)) {
                    packed_.growth_policy = previous;
                    XBUFFER_THROW(XBadAlloc());
                }
            }
            // (It takes no XStorage::Pinned: plan_storage.)
            if (policy == XGrowPolicy::Relocating) buffer_.unpin();
            packed_.growth_policy = policy;
        }
        XStorageKind storage_kind() const noexcept {
            if (!buffer_.is_slot()) return XStorageKind::Vm;
            return buffer_.movable() ? XStorageKind::MovableSlot : XStorageKind::PinnedSlot;
        }
        // False on a movable slot or a Relocating buffer, whose payload address can change.
        bool address_stable() const noexcept {
            return !buffer_.movable() && packed_.growth_policy != XGrowPolicy::Relocating;
        }
        // The largest payload this buffer reaches without moving (a
        // relocating buffer's current reservation). Inside a pin scope it
        // grows past a slot's too (open_window).
        size_type reservation_limit() const noexcept { return buffer_.reservation_limit(); }
        // Whether edit()'s entry may move the payload first: a relocating
        // buffer whose reservation, no longer a slot, is below its maximum. A
        // scope on a slot needs no room ahead.
        bool moves_at_edit() const noexcept {
            return packed_.growth_policy == XGrowPolicy::Relocating && !buffer_.is_slot() &&
                   buffer_.reservation_limit() < buffer_.maximum_capacity();
        }
        // Discards the pages of free slots (see xbuffer_slot_storage.hpp);
        // this thread's free control blocks go to the other threads.
        static void trim_slot_storage() noexcept {
            detail::SplitWindows::clear();
            detail::SlotSlab::trim();
            detail::XCtlPool::trim();
        }
        static XSlotStorageStats slot_storage_stats() noexcept { return detail::SlotSlab::stats(); }
        // Inside a transaction: Failed, nothing reclaimed, invalid_state
        // recorded (it rolls back; its rollback writes the old image there).
        detail::VmReclaimResult reclaim_tail_pages() noexcept {
            if (tx_) [[unlikely]] {
                record_error(XErrc::invalid_state);
                return {detail::VmReclaimStatus::Failed};
            }
            XBUFFER_DETAIL_CHANGE(*this, "reclaim_tail_pages()");
            if (split()) return {detail::VmReclaimStatus::NoOp};
            return buffer_.reclaim_tail();
        }
        // Makes every page of the current storage (not the limit) resident
        // and writable, no byte changed: madvise(MADV_POPULATE_WRITE) on
        // Linux, else an atomic "or 0" per page. Cold; repeatable.
        XBUFFER_DETAIL_COLD void prefault() noexcept {
            XBUFFER_DETAIL_CHANGE(*this, "prefault()");
            release_held();
            if (split()) return;  // (every page its blocks lie on was written)
            if (!detail::populate_write_pages(buffer_.data(), buffer_.size()))
                detail::touch_pages(buffer_.data(), buffer_.size());
        }

        // Numeric reservation parameters are legacy minimum hints, not hard limits.
        static size_type capacity_from_hint(size_type size, size_type hint = 0) {
            if (size > MAX_PAYLOAD || hint > MAX_PAYLOAD)
                XBUFFER_THROW(XBadAlloc(XErrc::capacity_exceeded, detail::payload_limit_message));
            return std::max({size, hint, DEFAULT_MAXIMUM_CAPACITY});
        }

        explicit XBufferCore(size_type size) {
            XBUFFER_VREQUIRE(init_fresh(size, capacity_from_hint(size)));
        }

        XBufferCore(size_type size, size_type max_reserved) {
            XBUFFER_VREQUIRE(init_fresh(size, capacity_from_hint(size, max_reserved)));
        }

        XBufferCore(size_type size, MaximumCapacity cap) : packed_{.growth_policy = cap.growth} {
            XBUFFER_VREQUIRE(init_fresh(size, cap.value, cap.pool, cap.storage, cap.reserve));
        }

        XBufferCore(const char* data, size_type size) {
            XBUFFER_VREQUIRE(init_from_bytes(data, size, capacity_from_hint(size)));
        }

        XBufferCore(const char* data, size_type size, size_type max_reserved) {
            XBUFFER_VREQUIRE(init_from_bytes(data, size, capacity_from_hint(size, max_reserved)));
        }

        XBufferCore(const char* data, size_type size, MaximumCapacity cap) : packed_{.growth_policy = cap.growth} {
            XBUFFER_VREQUIRE(init_from_bytes(data, size, cap.value, cap.pool, cap.storage, cap.reserve));
        }

        // An admitted wire's image: dense (extent_count 0), `stored` is the
        // whole image; sparse, `stored` is the 40-byte header and `extents`
        // the table, its bytes after it (gaps load as zero). The copied
        // header's extent count is cleared.
        struct WirePayload {
            const char* stored;
            const void* extents;
            std::size_t extent_count;
        };
        XBufferCore(WirePayload wire, size_type size, MaximumCapacity cap) : packed_{.growth_policy = cap.growth} {
            XBUFFER_VREQUIRE(init_from_wire(wire, size, cap.value, cap.pool, cap.storage, cap.reserve));
        }

        uint64_t epoch() const noexcept { return m_epoch; }

        bool grow(size_type extra_bytes) {
            XBUFFER_DETAIL_CHANGE(*this, "grow()");
            if (extra_bytes == 0) return true;
            if (buffer_.empty() || extra_bytes > buffer_.maximum_capacity() - buffer_.size()) return false;
            // The allocator reads the storage's logical extent directly. No segment
            // reopen, offset rewrite, or potentially throwing allocator update follows.
            const auto target = buffer_.size() + extra_bytes;
            if (buffer_.grow_to(target)) return true;
            if (packed_.pinned) return window_room(target) == XErrc::ok;
            // A too-small movable slot or relocating buffer moves: pointers
            // into the payload are invalidated (epoch), proxies re-resolve.
            return (buffer_.movable() || packed_.growth_policy == XGrowPolicy::Relocating) &&
                target > buffer_.reservation_limit() && move_keeping_touches(target);
        }

        // make_room(bytes): afterwards allocations of `bytes` in total (8-byte multiples, alignment at most 8;
        // add alignment - 8 per block above that) succeed without growth or a move. Grows in place where the
        // reservation allows, else moves a relocating buffer or movable slot (epoch). Never throws: ok,
        // capacity_exceeded past the maximum, out_of_storage when the OS refuses, invalid_state without a payload;
        // on failure nothing changed. An allocation that splits a free block may also grow the free directory into
        // that room (a proxy then makes room again).
        // has_room: `bytes` more fit in the committed payload (proxies then run the operation inline).
        // (The header's used_end as it stands: a payload a proxy reached
        // has its arena. One below the header or past the size only takes
        // the slow path, or bumps as the allocator would anyway.)
        XBUFFER_DETAIL_INLINE bool has_room(size_type bytes) const noexcept {
            const size_type size = buffer_.size();
            if (size < sizeof(arena_header)) [[unlikely]] return false;
            const size_type used = arena_unchecked()->used_end;
            // (used_end is 32-bit and bytes a size in memory: no overflow.)
            return used + bytes <= size;
        }

        // Room for `bytes` more without moving (growing in place where the
        // policy allows): ok, or why not. A recorded failure refuses at
        // once. Used by the fail-soft preflight of builds without
        // exceptions.
        XErrc reserve_in_place(size_type bytes) noexcept {
            if (ctl_ && ctl_->sticky != XErrc::ok) return ctl_->sticky;
            if (buffer_.empty()) return XErrc::invalid_state;
            const size_type used = used_end_clamped();
            if (bytes > MAX_PAYLOAD - used) return past_reach(bytes);
            const size_type need = used + bytes;
            if (need <= buffer_.size()) return XErrc::ok;
            if (need > buffer_.maximum_capacity()) return XErrc::capacity_exceeded;
            if (packed_.growth_policy == XGrowPolicy::Explicit) return XErrc::out_of_storage;
            if (need > buffer_.reservation_limit()) return packed_.pinned ? window_room(need) : XErrc::out_of_storage;
            // extend_allocation's growth, without its throw.
            note_growth();
            return grow_for_room(extent_target(need, buffer_.reservation_limit()), need);
        }

        // reserve_in_place for one block, which a free block can hold too.
        XErrc reserve_block_in_place(std::size_t bytes, std::size_t alignment) noexcept {
            if (ctl_ && ctl_->sticky != XErrc::ok) return ctl_->sticky;
            if (buffer_.empty()) return XErrc::invalid_state;
            if (bytes > MAX_PAYLOAD - 8u) return XErrc::capacity_exceeded;
            const size_type block = (static_cast<size_type>(bytes) + 7u) & ~size_type(7u);
            if (alignment > 8) return reserve_in_place(block + (alignment - 8u));
            return holds_free_block(static_cast<std::uint32_t>(block)) ? XErrc::ok : reserve_in_place(block);
        }

        XErrc make_room(size_type bytes) noexcept {
            return make_room_impl(bytes, false);
        }

        XErrc make_proxy_room(size_type bytes) noexcept {
            return make_room_impl(bytes, true);
        }
        // make_proxy_room for a write that can lay the content out instead
        // (Anchor::room_at_maximum): refused, as at the maximum, when the
        // storage would get longer and layout_pays().
        XErrc make_write_room(size_type bytes) noexcept {
            return make_room_impl(bytes, true, true);
        }
        // The room after all, when the layout it was refused for gave none:
        // `refused`, its answer, at the maximum.
        XBUFFER_DETAIL_COLD XErrc make_room_instead(std::size_t bytes, XErrc refused) noexcept {
            if (bytes > MAX_PAYLOAD) return refused;
            const XErrc room = make_proxy_room(static_cast<size_type>(bytes));
            return room == XErrc::capacity_exceeded ? refused : room;
        }
        // make_proxy_room at the entry of a pin scope that names its growth:
        // the content laid out first when that pays (make_write_room refuses).
        XErrc make_scope_room(size_type bytes) noexcept {
            const XErrc room = make_write_room(bytes);
            return room == XErrc::capacity_exceeded ? make_scope_room_laid_out(bytes) : room;
        }
        XBUFFER_DETAIL_COLD XErrc make_scope_room_laid_out(size_type bytes) noexcept {
            if (!layout_pays()) return XErrc::capacity_exceeded;
            return relayout_for_growth({0, 0, bytes}) == XErrc::ok ? XErrc::ok : make_proxy_room(bytes);
        }

    private:
        XErrc make_room_impl(size_type bytes, bool proxy, bool lays_out = false) noexcept {
            if (buffer_.empty()) [[unlikely]] return XErrc::invalid_state;
            const size_type used = used_end_clamped();
            if (bytes > MAX_PAYLOAD - used) return past_reach(bytes);
            const size_type need = used + bytes;
            if (need <= buffer_.size()) [[likely]] return XErrc::ok;
            return make_room_slow(need, proxy, lays_out);
        }

    public:
        // Whether a proxy write may rearrange the content by itself. Not in a
        // pin scope, nor in a buffer created with XStorage::Pinned (plain
        // references into it are kept outside scopes; address_stable() does
        // not tell, a default buffer in a VM reservation has it too), nor in
        // one that applied a delta in this epoch (a replica: its layout is
        // its sender's).
        bool content_may_move() const noexcept {
            return !packed_.pinned && !buffer_.pinned() && !follows_delta();
        }
        // Whether a write that needs longer storage lays the content out
        // first: free blocks are at least half of the used bytes. A layout
        // leaves none, so as many bytes as the content has are freed before
        // the next one, and they pay for it. Not in a transaction (its commit
        // asks).
        XBUFFER_DETAIL_NOINLINE bool layout_pays() const noexcept {
            return !tx_ && content_may_move() && root_key_ && root_key_->relayout && half_free();
        }
        // The content laid out again with the room a write needs, its freed
        // blocks and spare capacity shed (XUntypedBuffer::relayout_growing of
        // the bound root type: proxies stay valid, plain references do not):
        // instead of longer storage when layout_pays(), and the last try
        // before the maximum refuses a proxy write. The storage's length goes
        // back to twice the content, or growth inside pin scopes, which
        // doubles it, would ask layout_pays() ever later (not in a
        // transaction: a rollback writes the old image into it).
        // capacity_exceeded, and nothing changed, when the content may not
        // move, without a verified root, and when it does not fit.
        XBUFFER_DETAIL_NOINLINE XErrc relayout_for_growth(const detail::GrowthRequest& request) noexcept {
            if (!content_may_move() || !root_key_ || !root_key_->relayout) return XErrc::capacity_exceeded;
            const XErrc room = root_key_->relayout(*this, request);
            if (room == XErrc::ok && !tx_) {
                const std::size_t length = std::size_t(arena()->used_end) * 2u + request.block + request.extra;
                if (length < buffer_.size()) buffer_.resize_logical(length);
            }
            return room;
        }

        // ---- proxy transactions (XUntypedBuffer::transact) ----------------
        // The undo log of the transaction running on this owner, or null.
        detail::TxLog* tx_log() const noexcept { return tx_; }
        // Starts a transaction with `log` (idle): the header and the free
        // directory copied, room reserved for every block, proxy writes
        // hooked. host_allocation_failed when the room cannot be reserved
        // (nothing started).
        XBUFFER_DETAIL_NOINLINE XErrc tx_begin(detail::TxLog& log) noexcept {
            char* const base = buffer_.data();
            const auto used = static_cast<std::uint32_t>(used_end_clamped());
            std::uint32_t dir_at = 0, dir_len = 0;
            if (const std::uint32_t dir = inband_word(base + inband_dir_at); dir != 0 && dir < used) {
                dir_len = (std::min)(inband_dir_bytes(inband_word(base + dir + 4u)), used - dir);
                dir_at = dir;
            }
            if (!log.reserve(used, dir_len)) return XErrc::host_allocation_failed;
            log.owner = this;
            log.start_used = used;
            log.hi_used = used;
            log.limit = used;
            log.grew = false;
            log.image_taken = false;
            log.free_state = false;
            log.free_table_lost = flags_.free_table_lost;
            log.bytes_n = 0;
            log.saved_n = 0;
            log.image_used = 0;
            std::memcpy(log.header, base, sizeof(log.header));
            log.dir_at = dir_at;
            log.dir_len = dir_len;
            if (dir_len != 0) std::memcpy(log.dir, base + dir_at, dir_len);
            // The touch log's short path stays off until the end (a delta
            // inside the transaction is refused; its token no longer matches
            // any baseline's).
            if (touch_log_) {
                log.token = touch_log_->token;
                touch_log_->token ^= detail::TxLog::token_flip;
            }
            tx_ = &log;
            sync_hooks();
            return XErrc::ok;
        }
        // Ends the transaction keeping what it wrote: a touch log gets the
        // write set (the allocator and the proxies skipped their touches). A
        // buffer that relayouted inside refits now; one that grew inside is
        // laid out now when that pays.
        XBUFFER_DETAIL_NOINLINE void tx_commit() noexcept {
            detail::TxLog& log = *tx_;
            tx_touch_write_set(log);
            const bool relayouted = log.image_taken, grew = log.grew;
            tx_end(log);
            if (relayouted) [[unlikely]] refit_smaller(used_end_clamped());
            else if (grew && layout_pays()) [[unlikely]] (void)relayout_for_growth({});
        }
        // Ends the transaction undoing what it wrote: the image before a
        // relayout, the saved blocks, the bytes past the starting used size
        // cleared, the directory, the header, the free state flag; the
        // recorded failure is cleared. After an image the lineage moves on
        // (cached addresses were the relayout's).
        XBUFFER_DETAIL_NOINLINE void tx_rollback() noexcept {
            detail::TxLog& log = *tx_;
            char* const base = buffer_.data();
            const std::uint32_t used = static_cast<std::uint32_t>(used_end_clamped());
            std::uint32_t hi = (std::max)(log.hi_used, used);
            if (log.image_taken) {
                std::memcpy(base, log.image, log.image_used);
                hi = (std::max)(hi, log.image_used);
            }
            const char* from = log.bytes;
            for (std::size_t i = 0; i < log.saved_n; ++i) {
                std::memcpy(base + log.saved[i].at, from, log.saved[i].bytes);
                from += log.saved[i].bytes;
            }
            if (hi > log.start_used) std::memset(base + log.start_used, 0, hi - log.start_used);
            if (log.dir_len != 0) std::memcpy(base + log.dir_at, log.dir, log.dir_len);
            std::memcpy(base, log.header, sizeof(log.header));
            flags_.free_table_lost = log.free_table_lost;
            if (log.image_taken) {
                if (ctl_) {
                    ctl_->version += 2;
                    ctl_->settle();
                }
                advance_epoch();
            }
            drop_error();
            tx_end(log);
        }
        // Before a relayout inside the transaction: the whole image, once;
        // later writes are not saved. False when it cannot be kept.
        XBUFFER_DETAIL_NOINLINE bool tx_image() noexcept {
            detail::TxLog& log = *tx_;
            const auto used = static_cast<std::uint32_t>(used_end_clamped());
            log.hi_used = (std::max)(log.hi_used, used);  // a relayout may leave bytes up to here
            if (log.image_taken) return true;
            if (!detail::TxLog::grow(log.image, log.image_cap, used, 1u)) return false;
            std::memcpy(log.image, buffer_.data(), used);
            log.image_used = used;
            log.image_taken = true;
            log.limit = 0;
            return true;
        }

        // The allocator is about to write image bytes [offset, offset +
        // bytes) and the free state: saved (out of line, so the allocator's
        // inline paths carry only the test).
        XBUFFER_DETAIL_NOINLINE void tx_save_free(std::uint32_t offset, std::size_t bytes) noexcept {
            tx_->save_free(buffer_.data(), offset, bytes);
        }
        // Ends a transaction whose content was replaced or moved away (a
        // reset, reload or clone_into, a move or swap of this owner): what
        // it wrote stays; transact reports invalid_state.
        XBUFFER_DETAIL_NOINLINE void tx_abandon() noexcept {
            if (tx_) tx_end(*tx_);
        }
        // tx_abandon for a move whose fast path already took this owner's
        // content and touch log to `now` (move_from).
        XBUFFER_DETAIL_COLD void tx_end_moved(XBufferCore& now) noexcept {
            tx_end(*tx_, now);
            now.sync_hooks();
        }

    private:
        // `content`: the owner of the transaction's content and touch log
        // (this one, unless a move took them).
        void tx_end(detail::TxLog& log) noexcept { tx_end(log, *this); }
        void tx_end(detail::TxLog& log, XBufferCore& content) noexcept {
            log.clear_bits();
            log.owner = nullptr;
            if (content.touch_log_ && content.touch_log_->token == (log.token ^ detail::TxLog::token_flip))
                content.touch_log_->token = log.token;
            tx_ = nullptr;
            sync_hooks();
            if (log.bytes_cap > detail::TxLog::keep_max || log.image_cap > detail::TxLog::keep_max) log.release();
        }
        // The commit's touches: the saved blocks as runs (a gap of one block
        // joins, as the touch list does), the header's directory words and
        // the directory when they changed, and the bytes past the starting
        // used size. After an image the write set says nothing: a relayout
        // advanced the epoch already, a replaced free table loses the log.
        XBUFFER_DETAIL_NOINLINE void tx_touch_write_set(detail::TxLog& tx) noexcept {
            detail::DeltaTouchLog* const log = touch_log_.get();
            if (!log || log->lost || log->epoch != m_epoch) return;
            if (tx.image_taken) [[unlikely]] return log->lose();
            const char* const base = buffer_.data();
            const auto used = static_cast<std::uint32_t>(used_end_clamped());
            if (tx.free_state && std::memcmp(base + inband_dir_at, tx.header + inband_dir_at, 8) != 0)
                log->add(static_cast<std::uint32_t>(inband_dir_at), 8u);
            tx.sort_dirty();
            const std::uint32_t cut = (std::min)(tx.start_used, used);
            std::uint32_t run_at = 0, run_end = 0;
            bool open = false;
            const auto emit = [&](std::uint32_t at, std::uint32_t end) noexcept {
                if (at < root_at) at = root_at;
                if (end > cut) end = cut;
                if (end > at) log->add(at, end - at);
            };
            for (std::size_t i = 0; i < tx.dirty_n; ++i) {
                std::uint64_t m = tx.bits[tx.dirty[i]];
                const std::uint32_t first = tx.dirty[i] << 6;  // its first block
                while (m != 0) {
                    const unsigned lo = static_cast<unsigned>(std::countr_zero(m));
                    const std::uint64_t rest = ~m >> lo;
                    const unsigned len = rest != 0 ? static_cast<unsigned>(std::countr_zero(rest)) : 64u - lo;
                    const std::uint32_t at = (first + lo) << 6, end = (first + lo + len) << 6;
                    if (open && at <= run_end + 64u) {
                        run_end = end;
                    } else {
                        if (open) emit(run_at, run_end);
                        run_at = at;
                        run_end = end;
                        open = true;
                    }
                    m = lo + len >= 64u ? 0 : m & (~std::uint64_t(0) << (lo + len));
                }
            }
            if (open) emit(run_at, run_end);
            if (tx.free_state && tx.dir_len != 0 && std::memcmp(base + tx.dir_at, tx.dir, tx.dir_len) != 0)
                log->add(tx.dir_at, tx.dir_len);
            if (used > tx.start_used) log->add(tx.start_used, used - tx.start_used);
        }

    public:
        // ---- one thread per buffer (XBUFFER_USE_CHECK only; called through
        // the XBUFFER_DETAIL_THREAD_* macros, which are empty without it).
        // thread_enter / thread_leave: an operation that keeps the buffer in
        // use starts and ends on this object (the same thread may nest them).
        // thread_use: no other thread is inside one. A failed check stops the
        // program (detail::thread_check_failed).
#if XBUFFER_USE_CHECK
        void thread_enter(const char* what) noexcept { thread_gate_.enter(what); }
        void thread_leave() noexcept { thread_gate_.leave(); }
        void thread_use(const char* what) const noexcept { thread_gate_.use(what); }
        detail::ThreadGate& thread_gate() const noexcept { return thread_gate_; }
        // The borrow checks (XBUFFER_DETAIL_CHANGE, XBUFFER_DETAIL_SCOPE_END)
        // and the hold of an XBorrowedWire of this buffer.
        void borrow_change(const char* what) const noexcept { thread_gate_.change(what); }
        void borrow_scope_end(const char* what) const noexcept { thread_gate_.scope_end(what); }
        detail::BorrowHold borrow_hold() const noexcept {
            const Split* const split = split_state();
            return detail::BorrowHold(thread_gate_, buffer_.data(), used_end_clamped(), split ? &split->map : nullptr);
        }
#endif

        // ---- control block, sticky error, pin scopes.

        // This lineage's control block (made on first use; null when no
        // block can be allocated, which error() then tells).
        XBUFFER_DETAIL_INLINE detail::XCtl* control() noexcept {
            XBUFFER_DETAIL_THREAD_USE(*this, "a proxy (root(), ref()) or a pin scope");
            // Acquire: a block another thread published (make_ctl) is seen
            // whole; the same instruction as a plain load on x86-64. The
            // slow path loads again, as before the compare-and-swap: a
            // result merged from both paths would be tested again on the
            // fast one by Clang.
            const std::atomic_ref<detail::XCtl*> published(ctl_);
            detail::XCtl* ctl = published.load(std::memory_order_acquire);
            if (!ctl) [[unlikely]] {
                make_ctl();
                ctl = published.load(std::memory_order_acquire);
            }
            return ctl;
        }
        // The first failure a proxy or pin scope recorded (fail-soft). A
        // failed buffer refuses the emission entries until clear_error().
        XErrc error() const noexcept {
            return ctl_ ? ctl_->sticky : ctl_refused() ? XErrc::host_allocation_failed : XErrc::ok;
        }
        bool ok() const noexcept { return error() == XErrc::ok; }
        // No control block could be allocated for a proxy or a scope: what
        // asked for it did nothing, and with no block to record that in, the
        // flags do. error() is host_allocation_failed until clear_error(), the
        // end of the content, or a block made later, which takes the failure
        // over.
        bool ctl_refused() const noexcept { return (flags_.spare_watch & ctl_refused_on) != 0; }
        // What failed and what to do instead, in one sentence ("" without a
        // failure): the failing operation's own on the thread it failed on,
        // until another failure there; otherwise the code's. Copy it to keep it.
        const char* error_message() const noexcept {
            const XErrc code = error();
            const detail::FailureText& last = detail::failure_text();
            const bool own = code != XErrc::ok && ctl_ && last.ctl == ctl_ && last.birth == ctl_->birth && last.code == code;
            return own ? last.text : detail::failure_advice(code);
        }
        void clear_error() noexcept {
            XBUFFER_DETAIL_CHANGE(*this, "clear_error()");
            drop_error();
        }
        // This thread's sentence too: the next failure, perhaps on another
        // thread, may have the same code.
        void drop_error() noexcept {
            if (!ctl_) return forget_refused_ctl();
            ctl_->sticky = XErrc::ok;
            detail::FailureText& last = detail::failure_text();
            if (last.ctl == ctl_) last.ctl = nullptr;
        }
        // Records a failure (never ok) and its sentence (null: the code's)
        // unless an earlier one is recorded. Without a block the refusal of
        // one is what stays recorded.
        XBUFFER_DETAIL_COLD void record_error(XErrc code, const char* text = nullptr) noexcept {
            if (auto* ctl = control()) record_in(*ctl, code, text);
        }
        static XBUFFER_DETAIL_COLD void record_in(detail::XCtl& ctl, XErrc code, const char* text) noexcept {
            if (ctl.sticky != XErrc::ok) return;
            ctl.sticky = code;
            detail::FailureText& last = detail::failure_text();
            if (text) {
                last.ctl = &ctl;
                last.birth = ctl.birth;
                last.code = code;
                std::snprintf(last.text, sizeof(last.text), "%s", text);
            } else if (last.ctl == &ctl) {
                last.ctl = nullptr;
            }
            // Drop the touch log's token (the delta short path checks only
            // it), so the general path refuses the delta; it pairs again
            // after clear_error().
            if (ctl.core && ctl.core->touch_log_) ctl.core->touch_log_->token = 0;
        }
        // An open pin scope: the payload does not move, retired blocks wait.
        bool pinned() const noexcept { return packed_.pinned; }
        // The scope grew past the payload's slot, so its blocks lie in more
        // than one place (open_window).
        bool split() const noexcept { return (flags_.spare_watch & split_on) != 0; }

        // A buffer with a recorded failure emits nothing: `out` is cleared,
        // then XException(error()) or, without exceptions, the fatal
        // handler (the try_* entries return the error).
        XBUFFER_DETAIL_INLINE bool refuse_failed_emit(std::string& out) {
            if (!emit_failed()) [[likely]] return false;
            return refuse_failed_emit_slow(out);
        }
        XBUFFER_DETAIL_INLINE bool emit_failed() const noexcept {
            return ctl_ ? ctl_->sticky != XErrc::ok : ctl_refused();
        }
        // emit_failed() for the fast paths that also test the flags
        // (send_flags_clear), where a refused control block shows.
        XBUFFER_DETAIL_INLINE bool block_failed() const noexcept { return ctl_ && ctl_->sticky != XErrc::ok; }
        XBUFFER_DETAIL_INLINE bool refuse_block_failure(std::string& out) {
            if (!block_failed()) [[likely]] return false;
            return refuse_failed_emit_slow(out);
        }
        XBUFFER_DETAIL_NOINLINE bool refuse_failed_emit_slow(std::string& out) {
            out.clear();
            const std::string message = failed_emit_message();
#if XBUFFER_NO_EXCEPTIONS
            detail::fatal(error(), message.c_str());
#else
            throw XException(error(), message);
#endif
        }
        XBUFFER_DETAIL_INLINE detail::vstatus refuse_failed_emit_v(std::string& out) {
            if (!emit_failed()) [[likely]] return detail::vok();
            return refuse_failed_emit_v_slow(out);
        }
        XBUFFER_DETAIL_NOINLINE detail::vstatus refuse_failed_emit_v_slow(std::string& out) {
            out.clear();
            XBUFFER_VFAIL(XException, error(), failed_emit_message());
        }
        std::string failed_emit_message() const {
            return std::string("the buffer has a recorded failure (") + to_string(error()) +
                "); it emits no wire until clear_error(): " + error_message();
        }

        // Pin quarantine builds (XBUFFER_PIN_QUARANTINE, part of
        // XBUFFER_HARDENED) emit only outside pin scopes: a block retired in a
        // scope is in neither the live set nor the free directory, so an
        // image, delta or clone made inside it is refused by full-tier
        // receivers. Inside any scope the image, delta and clone entries clear
        // `out` (if given) and throw XException(borrowed) (fatal without
        // exceptions; try_* return it); nothing is changed or recorded.
        // save_compact writes a new layout and is not refused. Other builds:
        // no code.
        XBUFFER_DETAIL_INLINE void refuse_pinned_emit(const char* entry, std::string* out = nullptr) const {
            XBUFFER_DETAIL_THREAD_USE(*this, entry);
            if constexpr (detail::pin_quarantine) {
                if (pinned()) [[unlikely]] refuse_pinned_emit_slow(entry, out);
            } else {
                release_held();
                (void)entry;
                (void)out;
            }
        }
        XBUFFER_DETAIL_INLINE detail::vstatus refuse_pinned_emit_v(const char* entry, std::string* out = nullptr) const {
            XBUFFER_DETAIL_THREAD_USE(*this, entry);
            if constexpr (detail::pin_quarantine) {
                if (pinned()) [[unlikely]] return refuse_pinned_emit_v_slow(entry, out);
            } else {
                release_held();
                (void)entry;
                (void)out;
            }
            return detail::vok();
        }
        static std::string pinned_emit_message(const char* entry) {
            return std::string(entry) +
                ": a pin scope (edit, read, build) is open; hardened builds emit only outside scopes";
        }
        [[noreturn]] XBUFFER_DETAIL_COLD static void refuse_pinned_emit_slow(const char* entry, std::string* out) {
            if (out) out->clear();
            const std::string message = pinned_emit_message(entry);
#if XBUFFER_NO_EXCEPTIONS
            detail::fatal(XErrc::borrowed, message.c_str());
#else
            throw XException(XErrc::borrowed, message);
#endif
        }
        XBUFFER_DETAIL_COLD static detail::vstatus refuse_pinned_emit_v_slow(const char* entry, std::string* out) {
            if (out) out->clear();
            XBUFFER_VFAIL(XException, XErrc::borrowed, pinned_emit_message(entry));
        }

        // Pin scope bracket (XUntypedBuffer::read / edit use it; nests): the
        // block the scope counts on. Entering fails (null) only when no
        // control block can be made. (Callers take the block from here: a
        // second control() would load ctl_ again.)
        detail::XCtl* pin_enter() noexcept {
            auto* ctl = control();
            if (!ctl) return nullptr;
            XBUFFER_DETAIL_THREAD_ENTER(*this, "an edit(), read() or build() scope or a proxy batch");
            ++ctl->borrow;
            packed_.pinned = true;
            return ctl;
        }
        // Bare pin scopes (edit, build, read with no block): the pin flag is the
        // whole scope. A block made while one is open counts it and is noted in
        // handoff_; the close then exits that block (pin_close_bare_slow). A bare
        // scope may open when no scope is open and there is no block, handoff or
        // quarantined block: Packed's bytes 1 to 3 are zero.
        XBUFFER_DETAIL_INLINE bool pin_bare_free() const noexcept { return packed_low_word() < 0x100u; }
        // edit's fast entry: a bare scope may open and the policy is not
        // Relocating (edit may move that first): one compare of Packed's low
        // word.
        XBUFFER_DETAIL_INLINE bool edit_quiet() const noexcept {
            static_assert(static_cast<int>(XGrowPolicy::Relocating) == 3);
            return packed_low_word() < 3u;
        }
        void pin_open_bare() noexcept {
            XBUFFER_DETAIL_THREAD_ENTER(*this, "an edit(), read() or build() scope");
            packed_.pinned = true;
        }
        // Closes a bare scope. False: a failure was recorded inside it.
        XBUFFER_DETAIL_INLINE bool pin_close_bare() noexcept {
            XBUFFER_DETAIL_THREAD_LEAVE(*this);
            if (scope_marks() != 0) [[unlikely]] return pin_close_bare_slow();
            packed_.pinned = false;
#if defined(XBUFFER_STRESS_RELOCATE)
            stress_relocate();
#endif
            return true;
        }
        // Closes a scope opened by pin_enter. `ctl` is pin_enter's block: it
        // follows the content to its current owner. (The caller ends the
        // thread hold on the object it entered on: thread_leave.)
        static void pin_exit(detail::XCtl* ctl) noexcept {
            if (!ctl || ctl->borrow == 0) return;
            if (--ctl->borrow != 0) return;
            if (auto* core = ctl->core) {
                core->release_held();
                core->packed_.pinned = false;
                core->release_quarantine();
#if defined(XBUFFER_STRESS_RELOCATE)
                core->stress_relocate();
#endif
            }
        }

    private:
        // A bare scope's close with work: a block took the scope over
        // (handoff_), or blocks wait in the quarantine.
        XBUFFER_DETAIL_NOINLINE bool pin_close_bare_slow() noexcept {
            if (detail::XCtl* const taken = handoff_) {
                handoff_ = nullptr;
                sync_blocked();
                const bool ok = taken->sticky == XErrc::ok;
                pin_exit(taken);
                return ok;
            }
            release_held();
            packed_.pinned = false;
            release_quarantine();
#if defined(XBUFFER_STRESS_RELOCATE)
            stress_relocate();
#endif
            return !ctl_refused();  // (a scope that opened bare had no failure)
        }
        // The lineage's first block, published with a compare-and-swap: when
        // two threads make it at once (which the one-thread rule forbids,
        // USER_GUIDE 3.6), one block stays and the other goes back to the
        // pool, so no proxy holds a block the buffer does not retire. ctl_
        // stays null when no block can be allocated: refuse_ctl().
        XBUFFER_DETAIL_NOINLINE void make_ctl() noexcept {
            detail::XCtl* made = nullptr;
            if (split_) made = std::atomic_ref<detail::XCtl*>(split_->block).exchange(nullptr, std::memory_order_acq_rel);
            if (!made) made = new_block();
            if (!made) return refuse_ctl();
            made->core = this;
            made->base = buffer_.data();
            // The hooks byte sync_hooks() would give it, before a proxy sees it.
            made->hooks = proxy_hooks();
            made->settle();
            detail::XCtl* seen = nullptr;
            if (!std::atomic_ref<detail::XCtl*>(ctl_).compare_exchange_strong(
                    seen, made, std::memory_order_acq_rel, std::memory_order_acquire)) [[unlikely]]
                return lost_ctl_race(made);
            // Only now, by the thread whose block stayed: a losing thread's
            // read of Packed would race with the write of `blocked` below.
            // Pinned without a block: a bare scope is open on this owner.
            // The block counts it, and the scope closes on it. Blocked
            // without one: an earlier block was refused, and this one holds
            // that failure.
            if (!pin_bare_free()) [[unlikely]] {
                made->borrow = packed_.pinned;
                if (packed_.pinned) handoff_ = made;
                if (ctl_refused()) {
                    made->sticky = XErrc::host_allocation_failed;
                    flags_.spare_watch &= static_cast<std::uint8_t>(~ctl_refused_on);
                }
            }
            // sync_blocked() without reading ctl_ again (a losing thread's
            // compare-and-swap may touch it meanwhile).
            packed_.blocked = 1;
        }
        static detail::XCtl* new_block() noexcept {
            XBUFFER_TRY {
                return detail::XCtlPool::acquire();
            } XBUFFER_CATCH(...) {
            }
            return nullptr;
        }
        // make_ctl lost to another thread's block: `made` goes back unused.
        XBUFFER_DETAIL_COLD static void lost_ctl_race(detail::XCtl* made) noexcept {
            detail::XCtlPool::release(made);
        }
        // No block for a proxy or a scope (ctl_refused).
        XBUFFER_DETAIL_COLD void refuse_ctl() noexcept {
            flags_.spare_watch |= ctl_refused_on;
            packed_.blocked = 1;
            if (touch_log_) touch_log_->token = 0;  // as record_in
        }
        XBUFFER_DETAIL_COLD void forget_refused_ctl() noexcept {
            flags_.spare_watch &= static_cast<std::uint8_t>(~ctl_refused_on);
            sync_blocked();
        }
        void sync_blocked() noexcept { packed_.blocked = ctl_ != nullptr || handoff_ != nullptr || ctl_refused(); }
        // The hooks bytes from this owner's state. The block's (proxies): a
        // transaction saves before writes (its commit touches the write
        // set), else a touch log records them. The allocator's
        // (flags_.hooks): both bits.
        void sync_hooks() noexcept {
            const unsigned touch = touch_log_ ? detail::XCtl::hook_touch : 0u;
            flags_.hooks = static_cast<std::uint8_t>(touch | (tx_ ? detail::XCtl::hook_tx : 0u));
            if (ctl_) {
                ctl_->hooks = proxy_hooks();
                ctl_->settle();
            }
        }
        std::uint16_t proxy_hooks() const noexcept {
            return tx_ ? detail::XCtl::hook_tx : touch_log_ ? detail::XCtl::hook_touch : std::uint16_t{0};
        }
        // The allocator's one test: a touch log or a transaction may need
        // its writes (the checked path tests each).
        XBUFFER_DETAIL_INLINE bool alloc_hooked() const noexcept { return flags_.hooks != 0; }
        // packed_ as one integer (see Packed). 0 is the default word.
        std::uint64_t packed_bits() const noexcept {
            std::uint64_t bits;
            std::memcpy(&bits, &packed_, sizeof(bits));
            return bits;
        }
        void set_packed_bits(std::uint64_t bits) noexcept { std::memcpy(static_cast<void*>(&packed_), &bits, sizeof(bits)); }
        // Packed's first four bytes (policy, pinned, blocked, quarantined)
        // as one little-endian word, and its blocked and quarantined bytes.
        std::uint32_t packed_low_word() const noexcept {
            std::uint32_t word;
            std::memcpy(&word, &packed_, sizeof(word));
            if constexpr (detail::host_big_endian) word = detail::byteswap32(word);
            return word;
        }
        std::uint16_t scope_marks() const noexcept {
            std::uint16_t marks;
            std::memcpy(&marks, reinterpret_cast<const unsigned char*>(&packed_) + offsetof(Packed, blocked), sizeof(marks));
            return marks;
        }
        // A bare scope that the content may leave (move, swap) gets its
        // block first, so the scope follows the content as a counted one.
        void promote_bare_pin() noexcept {
            if (packed_.pinned && !ctl_) [[unlikely]] make_ctl();
        }
        // The payload has a new address: proxies resolve again.
        void move_ctl() noexcept {
            if (!ctl_) return;
            ctl_->base = buffer_.data();
            ctl_->version += 2;
            ctl_->settle();
        }
        // After ctl_ changed hands: point it at this owner, mirror its pins.
        void adopt_ctl() noexcept {
            if (ctl_) {
                ctl_->core = this;
                ctl_->base = buffer_.data();
                sync_hooks();
            }
            if (split_) [[unlikely]] name_windows();
            packed_.pinned = ctl_ && ctl_->borrow != 0;
            sync_blocked();
        }
        void retire_ctl() noexcept {
            if (scope_marks() == 0) [[likely]] return;
            unpoison_held();
            if (split_) [[unlikely]] drop_split();
            if (!ctl_) return;
            detail::XCtlPool::release(ctl_);
            ctl_ = nullptr;
            packed_.pinned = false;
            quarantine_.clear();
            packed_.quarantined = 0;
            sync_blocked();
        }
        // The content is replaced (reload, reset, clone_into): proxies of it
        // go stale. An open scope keeps its block, which starts a new lineage
        // in place. Callers test scope_marks(): a bare scope can have split
        // the buffer, or hold retired blocks of the old content, which must
        // not be retired into the new one.
        XBUFFER_DETAIL_NOINLINE void end_lineage() noexcept {
            if (tx_) [[unlikely]] tx_abandon();
            unpoison_held();
            if (split_) [[unlikely]] drop_split();
            if (packed_.quarantined != 0) [[unlikely]] {  // (else nothing is listed: quarantine_block marks it)
                quarantine_.clear();
                packed_.quarantined = 0;
            }
            if (!ctl_) return forget_refused_ctl();
            ctl_->version += 2;
            ctl_->birth = ctl_->version;
            // settle(), as neither the version's parity nor the hooks changed.
            if (ctl_->plain_version != detail::XCtl::no_version) ctl_->plain_version = ctl_->version;
            ctl_->sticky = XErrc::ok;
        }
        // retire_block inside a pin scope: list the block (host memory). If
        // the list cannot grow, the block is never reused and the free state
        // is marked incomplete; the next complete image recovers it
        // (inband_lose).
        XBUFFER_DETAIL_NOINLINE void quarantine_block(void* ptr, std::uint32_t bytes) noexcept {
            const auto base = reinterpret_cast<std::uintptr_t>(buffer_.data());
            const auto address = reinterpret_cast<std::uintptr_t>(ptr);
            if (!ptr || bytes == 0 || address < base || address - base >= buffer_.size()) return;
            XBUFFER_TRY {
                quarantine_.push_back((std::uint64_t(address - base) << 32) | bytes);
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
                if (!tx_) ASAN_POISON_MEMORY_REGION(ptr, bytes);
#endif
            } XBUFFER_CATCH(...) {
                inband_lose();
            }
            packed_.quarantined |= scope_blocks;
        }

    public:
        // AddressSanitizer builds: a block retired in a pin scope is held, its
        // bytes poisoned, until the scope ends, so a plain reference kept past
        // the change that retired its block is reported at its next use. The
        // list is the quarantine's, but nothing is refused for it: what reads
        // the image as a whole and the scope's end put the held blocks back
        // first (release_held), by the rule of other builds. With pin
        // quarantine they stay listed and are only readable again. Other
        // builds: no code.
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
        void release_held() const noexcept {
            if (!quarantine_.empty()) [[unlikely]] const_cast<XBufferCore*>(this)->release_held_slow();
        }
        // The content goes, and its held blocks with it.
        void unpoison_held() const noexcept {
            for (const auto entry : quarantine_)
                ASAN_UNPOISON_MEMORY_REGION(buffer_.data() + (entry >> 32), static_cast<std::uint32_t>(entry));
        }

    private:
        // Most a scope holds: 1,024 blocks, 64 KiB, and a quarter of the room
        // it has left, so a scope near its maximum reuses blocks as in other
        // builds. A block past that is retired at once.
        static constexpr std::size_t held_blocks_max = 1024;
        static constexpr std::uint64_t held_bytes_max = std::uint64_t(64) * 1024;

        std::uint64_t held_bytes() const noexcept {
            std::uint64_t sum = 0;
            for (const auto entry : quarantine_) sum += static_cast<std::uint32_t>(entry);
            return sum;
        }
        // The image's length, and the most it can reach in the open scope.
        struct ScopeRoom { std::uint64_t used, limit; };
        ScopeRoom scope_room() const noexcept {
            if (const Split* const split = split_state())
                return {split->map(arena()->used_end), split->home.maximum_capacity};
            return {arena()->used_end, packed_.growth_policy == XGrowPolicy::Explicit ? buffer_.size()
                                       : splits() ? buffer_.maximum_capacity() : buffer_.reservation_limit()};
        }
        // Whether the open scope can hold `bytes` more. (Not in a transaction,
        // whose undo log copies whole 64-byte blocks.)
        bool can_hold(std::uint32_t bytes) const noexcept {
            if (tx_ || quarantine_.size() >= held_blocks_max) return false;
            const ScopeRoom room = scope_room();
            return room.used <= room.limit &&
                   held_bytes() + bytes <= (std::min)(held_bytes_max, (room.limit - room.used) / 4u);
        }
        // Whether the last block, instead of going on in a window, moves to a
        // fresh block of `new_bytes` so that the old one can be held. The hole
        // it leaves outlasts the scope: only in the first 1/128 of the maximum.
        bool holds_carried(std::uint32_t old_bytes, std::uint32_t new_bytes) const noexcept {
            const ScopeRoom room = scope_room();
            return can_hold(old_bytes) && room.used + new_bytes <= room.limit / 128u;
        }
        // False: the block is not held.
        XBUFFER_DETAIL_NOINLINE bool hold_block(void* ptr, std::uint32_t bytes) noexcept {
            const std::uint64_t at = reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(buffer_.data());
            if (bytes == 0 || (bytes & 7u) != 0 || at + bytes > used_end_clamped() || !can_hold(bytes)) return false;
            XBUFFER_TRY {
                quarantine_.push_back((at << 32) | bytes);
            } XBUFFER_CATCH(...) {
                return false;
            }
            packed_.quarantined |= scope_blocks;
            ASAN_POISON_MEMORY_REGION(ptr, bytes);
            return true;
        }
        XBUFFER_DETAIL_NOINLINE void release_held_slow() noexcept {
            unpoison_held();
            if constexpr (!detail::pin_quarantine) {
                auto blocks = std::move(quarantine_);
                quarantine_.clear();
                packed_.quarantined &= static_cast<std::uint8_t>(~scope_blocks);
                for (const auto entry : blocks)
                    retire_block<false>(buffer_.data() + (entry >> 32), static_cast<std::uint32_t>(entry));
                blocks.clear();
                quarantine_.swap(blocks);
            }
        }
#else
        static void release_held() noexcept {}
        static void unpoison_held() noexcept {}

    private:
        static constexpr std::uint64_t held_bytes() noexcept { return 0; }
#endif
        // Packed::quarantined, what a pin scope's close has to do besides
        // clearing the pin flag: retire the listed blocks (the bit also covers
        // a block whose listing failed), before that make a split buffer one
        // piece again, and after it move one that was refused room
        // (refuse_in_scope), else lay out one that grew (note_growth).
        // scope_whole, only while the image is read inside the scope: it stays
        // in one piece (splits()).
        static constexpr std::uint8_t scope_blocks = 1, scope_split = 2, scope_refused = 4, scope_whole = 8,
                                      scope_grew = 16;
        void release_quarantine() noexcept {
            if (packed_.quarantined) [[unlikely]] release_quarantine_slow();
        }
        XBUFFER_DETAIL_NOINLINE void release_quarantine_slow() noexcept {
            const bool grew = (packed_.quarantined & (scope_grew | scope_split)) != 0;
            if (packed_.quarantined & scope_split) {
                // (The blocks it listed go with the old layout.)
                if (lay_out_at_end()) quarantine_.clear();
                else merge_split();
            }
            const bool refused = (packed_.quarantined & scope_refused) != 0;
            auto blocks = std::move(quarantine_);
            quarantine_.clear();
            packed_.quarantined = 0;
            for (const auto entry : blocks) {
                const auto offset = static_cast<std::uint32_t>(entry >> 32);
                const auto bytes = static_cast<std::uint32_t>(entry);
                if (offset < buffer_.size() && bytes <= buffer_.size() - offset)
                    retire_block(buffer_.data() + offset, bytes);
            }
            // Keep the list's storage for the next scope (no host
            // allocation per scope); a large one is released.
            if (blocks.capacity() <= quarantine_keep_max && quarantine_.capacity() == 0) {
                blocks.clear();
                quarantine_.swap(blocks);
            }
            if (refused) [[unlikely]] make_refused_room();
            else if (grew) (void)lay_out_at_end();
        }
        // The end of a pin scope that grew: the content laid out when that
        // pays (a split buffer's from its parts, into its slot).
        bool lay_out_at_end() noexcept {
            if (!layout_pays()) return false;
            XBUFFER_DETAIL_SCOPE_END(*this, "a scope that laid the content out again");
            return relayout_for_growth({}) == XErrc::ok;
        }
        // The storage gets longer in a pin scope or a transaction, where the
        // content is not laid out: the end asks whether that pays.
        // One compare inline (half_free), the rest is rare.
        void note_growth() noexcept {
            if (half_free()) [[unlikely]] note_growth_half_free();
        }
        XBUFFER_DETAIL_COLD void note_growth_half_free() noexcept {
            if (!packed_.pinned && !tx_) return;
            if (tx_) tx_->grew = true;
            else packed_.quarantined |= scope_grew;
        }
        // Whether free blocks are at least half of the used bytes. (Stress
        // mode, test builds, XBUFFER_STRESS_LAYOUT: whether there are any.)
        bool half_free() const noexcept {
            const Split* const split = split_state();
            const std::uint64_t free = inband_free_bytes() + (detail::pin_quarantine ? 0u : held_bytes());
            const std::uint64_t used = arena()->used_end;
#if defined(XBUFFER_STRESS_LAYOUT)
            if (free != 0) return true;
#endif
            return free * 2u >= (split ? split->map(static_cast<std::uint32_t>(used)) : used);
        }
        // An operation in the open scope needs a payload of `need` bytes, which
        // the storage cannot reach while plain references may point into it.
        // The scope's close moves the content to storage that can, as the
        // operation would have outside the scope, so the next scope finds the
        // room.
        XErrc refuse_in_scope(size_type need) noexcept {
            const std::uint32_t before = packed_.quarantined & scope_refused ? refused_need_ : 0u;
            refused_need_ = std::max(before, static_cast<std::uint32_t>(need));
            packed_.quarantined |= scope_refused;
            return XErrc::borrowed;
        }
        XBUFFER_DETAIL_COLD void make_refused_room() noexcept {
            if (tx_ || refused_need_ <= buffer_.reservation_limit()) return;
            if (!buffer_.movable() && packed_.growth_policy != XGrowPolicy::Relocating) return;
            XBUFFER_DETAIL_SCOPE_END(*this, "a scope that was refused room");
            if (move_keeping_touches(refused_need_)) return;
#if XBUFFER_NO_EXCEPTIONS
            (void)detail::take_pending_error();
#endif
        }

    protected:
        // Whether the scope that just closed was refused room and its close
        // made it (asked once).
        bool take_refused_room() noexcept {
            const std::uint32_t need = std::exchange(refused_need_, 0u);
            return need != 0 && need <= buffer_.reservation_limit();
        }

    private:
        // ---- Split buffers -------------------------------------------------
        // The payload does not move inside a pin scope: plain references may
        // point into it. A buffer whose slot is full there splits. The slot
        // keeps what it holds, and later blocks lie in a window, each as far
        // from the window's payload as it will be from the image's start once
        // the parts are one piece. The window's payload lies `shift` bytes
        // past the slot's, so a block at image offset x is at x + shift from
        // the slot: heads, used_end and the free blocks all count from that one
        // base, and buffer_'s length is the window's end counted from it. A
        // larger window follows a full one. The scope's close copies the parts
        // into one storage (merge_split). Nothing outside a scope sees a split
        // buffer; what reads the image inside one takes a WholeImage.
        Split* split_state() const noexcept { return split() ? split_ : nullptr; }
        XBUFFER_DETAIL_COLD size_type split_size() const noexcept { return size_type(split_->map(arena()->used_end)); }

        // Whether a pin scope of this buffer grows past its storage: a movable
        // slot, or a window the content stayed in (other storage is a
        // reservation of the maximum, or chosen not to grow), of a root type
        // whose heads can be found. Not inside a transaction, whose undo log
        // names offsets of the slot, nor while the image is read (scope_whole).
        bool splits() const noexcept {
            return buffer_.movable() && root_key_ && root_key_->merge && !tx_ &&
                   packed_.growth_policy != XGrowPolicy::Explicit && !(packed_.quarantined & scope_whole);
        }
        // Stress mode (test builds, XBUFFER_STRESS_SPLIT): every pin scope
        // that takes bytes past the used end splits the buffer.
#if defined(XBUFFER_STRESS_SPLIT)
        bool split_due() const noexcept { return packed_.pinned && !split() && splits(); }
#else
        static constexpr bool split_due() noexcept { return false; }
#endif

        // More room inside a pin scope, need > reservation_limit(): the
        // window's, or a new one. ok; capacity_exceeded; borrowed when there
        // is no window; what unsplit_refusal says when the buffer cannot
        // split.
        XBUFFER_DETAIL_COLD XErrc window_room(size_type need) noexcept {
            return extend_window(need) ? XErrc::ok : open_window(need - used_end_clamped(), arena()->used_end);
        }

        // `bytes` more end past what an offset reaches: past every maximum,
        // but on a split buffer, whose offsets count the gap, maybe only past
        // the last window there can be (borrowed).
        XErrc past_reach(size_type bytes) const noexcept {
            return split() && bytes <= split_state()->home.maximum_capacity - get_size() ? XErrc::borrowed
                                                                                        : XErrc::capacity_exceeded;
        }

        // Why storage that does not split has no room for a payload of `need`
        // bytes: the maximum, the policy or the system (out_of_storage), or
        // the open scope, outside of which the payload could move.
        XErrc unsplit_refusal(size_type need) noexcept {
            if (need > buffer_.maximum_capacity()) return XErrc::capacity_exceeded;
            if (packed_.growth_policy == XGrowPolicy::Explicit || need <= buffer_.reservation_limit())
                return XErrc::out_of_storage;
            // (Reading the image asks for no room: scope_whole.)
            return packed_.pinned && !(packed_.quarantined & scope_whole) ? refuse_in_scope(need) : XErrc::borrowed;
        }

        // The split buffer's length becomes at least `required`, inside its
        // last window. False: not split, the window is too small, or the
        // system refused.
        XBUFFER_DETAIL_COLD bool extend_window(size_type required) noexcept {
            Split* const split = split_state();
            if (!split || required > buffer_.maximum_capacity()) return false;
            if (!split->last().reach(required - split->map.parts[split->map.count - 1u].shift)) return false;
            show_window(*split);
            return true;
        }
        // buffer_'s extent for the last window. (zero_from past the length:
        // no reload may take a split buffer's tail for the slot's,
        // settled_zero_tail.)
        void show_window(Split& split) noexcept {
            const size_type shift = split.map.parts[split.map.count - 1u].shift;
            const size_type length = shift + std::min(split.last().accessible(), split.home.maximum_capacity);
            buffer_.set_extent({length, shift + split.home.maximum_capacity, length + 1u});
        }

        // Splits the buffer (or, split already, opens a larger window) so that
        // `bytes` more fit. The last part ends at `at`: the end of the blocks,
        // or the start of the last one (carry_tail). Answers as window_room.
        XBUFFER_DETAIL_COLD XErrc open_window(size_type bytes, std::uint32_t at) noexcept {
            if (!packed_.pinned || !splits()) return unsplit_refusal(used_end_clamped() + bytes);
            Split* split = split_state();
            // The block a bare scope needs if the content leaves this object
            // while split (Split::block).
            struct Spare {
                detail::XCtl* block;
                ~Spare() { if (block) detail::XCtlPool::release(block); }
            } spare{split || ctl_ ? nullptr : new_block()};
            if (!split && !ctl_ && !spare.block) return XErrc::out_of_storage;
            const unsigned n = split ? split->map.count : 0u;
            const size_type used = split ? split->map(at) : at;
            const size_type maximum = split ? split->home.maximum_capacity : buffer_.maximum_capacity();
            if (bytes > maximum - used) return XErrc::capacity_exceeded;
            if (n == detail::SplitMap::capacity || detail::consume_vm_failure(detail::VmOperation::Reserve))
                return refuse_in_scope(used + bytes);
            char* const base = buffer_.data();
            // After the first the next one holds the maximum, or 64 MiB, then
            // four times as much: addresses that are not written take no
            // memory. Smaller ones that hold `bytes` when there is none; the
            // windows other threads keep idle go back before this gives up.
            using Window = detail::SplitWindow;
            using Windows = detail::SplitWindows;
            constexpr size_type second = size_type(64) << 20;
            const size_type need = used + bytes;
            const size_type low = std::max(std::bit_ceil(need + Window::header_bytes), Windows::least);
            // (Not the maximum and the header: the last 64 bytes are not worth twice the addresses.)
            const size_type high = std::max(std::bit_ceil(maximum), Windows::least);
            const char* const after = n ? split->last().payload() : base;
            const size_type wanted = std::max(low, n == 0 ? Windows::least
                : std::min(high, std::max(split->last().bytes * 4u, second)));
            Window window;
            for (bool reclaimed = false;;) {
                size_type size = wanted;
                while (!Windows::take(window, base, after, size, need, MAX_PAYLOAD, size >= high, this) && size != low)
                    size /= 2u;
                if (window.region) break;
                if (reclaimed || !Windows::reclaim()) return refuse_in_scope(need);
                reclaimed = true;
            }
            if (!split) {
                // From malloc: no new_handler runs.
                void* const memory = std::malloc(sizeof(Split));
                if (!memory) {
                    Windows::give(window, 0, 0, 0);
                    return XErrc::out_of_storage;
                }
                split = ::new (memory) Split;
                split->block = std::exchange(spare.block, nullptr);
                split->core = this;
                split->map.slot_end = at;
                split->home = buffer_.extent();
                split_ = split;
                flags_.spare_watch |= split_on;
                packed_.quarantined |= scope_split;
                // A replica that grows by itself no longer holds its sender's
                // image: no delta applies to it, as after a move.
                if (follows_delta()) {
                    if (touch_log_ && touch_log_->epoch == m_epoch) ++touch_log_->epoch;
                    advance_epoch();
                }
                follow_split(&split->map);
            }
            // A head in the window finds the owner here. This header has no
            // block and says there are more free bytes than any request, so
            // the inline bump and tail expansion leave the work to the owner.
            inband_set(window.payload() + inband_bytes_at, 0xfffffff8u);
            const auto shift = static_cast<std::uint32_t>(window.payload() - base);
            split->written[n] = split->map(arena()->used_end);
            split->map.parts[n] = {static_cast<std::uint32_t>(shift + used), shift};
            split->windows[n] = window;
            split->map.count = n + 1u;
            arena()->used_end = static_cast<std::uint32_t>(shift + used);
            show_window(*split);
            return XErrc::ok;
        }
        // The touch log records image offsets while the buffer is split, also
        // one made meanwhile. (Its token stays 0, so no delta takes the short
        // path, which reads the parts as the image.)
        void follow_split(const detail::SplitMap* map) noexcept {
            if (!touch_log_) return;
            touch_log_->split = map;
            touch_log_->dir_at = detail::DeltaTouchLog::no_dir;
            touch_log_->token = 0;
            touch_log_->settle();
        }
        // The content has a new owner.
        XBUFFER_DETAIL_COLD void name_windows() noexcept {
            Split& split = *split_;
            split.core = this;
            for (unsigned k = 0; k < split.map.count; ++k)
                detail::OwnerMap::owner_word(split.windows[k].payload()) = this;
        }

        // Storage for a split buffer's `used` bytes that reaches `room`, `want`
        // the size to aim at under Relocating: the smallest slot that does,
        // else a reservation of the maximum. The length is `used`, nothing
        // cleared.
        bool storage_for(detail::VirtualMemoryStorage& next, size_type used, size_type room, size_type maximum,
                         size_type want) noexcept {
            XBUFFER_TRY {
                if (packed_.growth_policy == XGrowPolicy::Relocating) {
                    if (!relocating_owner(next, used, maximum, want)) return false;
                } else if (const auto cls = detail::SlotGeometry::class_for(room); cls != detail::SlotGeometry::classes) {
                    if (!next.take_slot(cls, maximum, true)) return false;
                } else {
                    XBUFFER_VTRY_OR(false, detail::VirtualMemoryStorage::create_v(next, 0, maximum));
                }
                std::size_t clean_from = 0;
                XBUFFER_VTRY_OR(false, next.expose_for_overwrite_v(used, clean_from));
                return true;
            } XBUFFER_CATCH(...) {
            }
            return false;
        }

        // The image in one piece at `to`: the parts' bytes, then the heads
        // and the free blocks' links, which held the parts' distances. The
        // parts keep theirs. `to` may be the last window's payload (its bytes
        // are in place, before them only the header of open_window).
        XBUFFER_DETAIL_NOINLINE void write_whole(const Split& split, char* to, std::uint32_t used) const noexcept {
            const char* const base = buffer_.data();
            const detail::SplitMap& map = split.map;
            std::memcpy(to, base, map.slot_end);
            for (unsigned k = 0; k < map.count; ++k) {
                const char* const window = split.windows[k].payload();
                const size_type from = map.parts[k].from();
                if (window != to) std::memcpy(to + from, window + from, split.end_of(k, used) - from);
            }
            auto* const sm = std::launder(reinterpret_cast<arena_header*>(to));
            sm->used_end = used;
            if (map.count == 0) return;  // (open_copy)
            root_key_->merge(detail::SplitCopy{base, to, map});
            if (const std::uint32_t dir = inband_word(base + inband_dir_at); dir != 0) {
                sm->free_dir = map(dir);
                for (std::uint32_t k = 0, n = inband_word(base + dir); k < n; ++k) {
                    const std::uint32_t entry = dir + 8u + 8u * k + 4u;
                    for (std::uint32_t link = map(entry), at = inband_word(base + entry); at != 0;) {
                        const std::uint32_t next = inband_word(base + at);
                        inband_set(to + link, map(at));
                        link = map(at);
                        at = next;
                    }
                }
            }
        }

        // A pin scope of a split buffer closes: its content moves into one
        // storage of its own, the windows go back. Same lineage at a new
        // address, as replace_storage. When no storage can be had it stays in
        // the last window, which has room for all of it before its own blocks.
        XBUFFER_DETAIL_COLD void merge_split() noexcept {
            // (A read() scope too, where proxies may have written: a borrow made
            // in it reads the parts.)
            XBUFFER_DETAIL_SCOPE_END(*this, "a scope that grew past its slot");
            Split* const split = split_state();
            const std::uint32_t used = split->map(arena()->used_end);
            const size_type maximum = split->home.maximum_capacity;
            for (auto& entry : quarantine_)
                entry = (std::uint64_t(split->map(static_cast<std::uint32_t>(entry >> 32))) << 32) |
                        static_cast<std::uint32_t>(entry);
            buffer_.set_extent(split->home);
            detail::VirtualMemoryStorage next;
            if (storage_for(next, used, used, maximum, relocation_target(used))) {
                write_whole(*split, next.data(), used);
            } else {
#if XBUFFER_NO_EXCEPTIONS
                (void)detail::take_pending_error();
#endif
                write_whole(*split, split->last().payload(), used);
                next.adopt_window(split->last(), used, maximum);
            }
            unregister_registry();
            buffer_.swap(next);
            forget_reset_dirt();
            publish_host_owner();
            follow_split(nullptr);
            if (touch_log_ && touch_log_->epoch == m_epoch) ++touch_log_->epoch;  // (as move_keeping_touches)
            advance_epoch();
            end_split(split, used);
            move_ctl();
#if defined(XBUFFER_STRESS_RELOCATE)
            if (packed_.growth_policy == XGrowPolicy::Relocating) detail::StressGraveyard::bury(std::move(next));
#endif
            // `next` (the slot) is released here.
        }
        // A split buffer's content is about to be replaced: the slot is as it
        // was before the split, its blocks' bytes still there, the windows'
        // gone.
        XBUFFER_DETAIL_COLD void drop_split() noexcept {
            Split* const split = split_;
            if (split->entered) leave_whole();
            const std::uint32_t used = split->map(arena()->used_end);
            buffer_.set_extent(split->home);
            arena()->used_end = split->written[0];
            follow_split(nullptr);
            end_split(split, used);
        }
        // Gives the windows back (one adopted as storage is no longer there).
        void end_split(Split* split, size_type used) noexcept {
            for (unsigned k = split->map.count; k-- != 0;)
                if (split->windows[k].region)
                    detail::SplitWindows::give(split->windows[k], sizeof(arena_header), split->map.parts[k].from(),
                                               k + 1u < split->map.count ? split->written[k + 1u] : used);
            if (split->block) detail::XCtlPool::release(split->block);
            if (split->reader) split->reader->split_ = nullptr;
            split->~Split();
            std::free(split);
            split_ = nullptr;
            flags_.spare_watch &= static_cast<std::uint8_t>(~split_on);
            packed_.quarantined &= static_cast<std::uint8_t>(~scope_split);
        }

        // WholeImage: the image in one piece, in storage that reaches `room`
        // bytes, stands in for the slot. False when there is no storage for it.
        XBUFFER_DETAIL_COLD bool enter_whole(size_type room = 0) noexcept {
            release_held();
            Split& split = *split_;
            const std::uint32_t used = split.map(arena()->used_end);
            const size_type maximum = split.home.maximum_capacity;
            split.whole = detail::VirtualMemoryStorage{};
            room = std::max<size_type>(room, used);
            if (!storage_for(split.whole, used, room, maximum, room)) {
#if XBUFFER_NO_EXCEPTIONS
                (void)detail::take_pending_error();
#endif
                return false;
            }
            write_whole(split, split.whole.data(), used);
            split.record = std::move(owner_record_);
            split.flags = flags_;
            flags_.spare_watch &= ctl_refused_on;
            packed_.quarantined |= scope_whole;
            follow_split(nullptr);
            buffer_.swap(split.whole);
            publish_host_owner();
            split.entered = true;
            return true;
        }
        XBUFFER_DETAIL_COLD void leave_whole() noexcept {
            Split& split = *split_;
            unregister_registry();
            buffer_.swap(split.whole);
            split.entered = false;
            publish_host_owner();
            // A host callback may have moved the content or made its block.
            if (ctl_ && ctl_->base != buffer_.data()) [[unlikely]] move_ctl();
            owner_record_ = std::move(split.record);
            flags_.free_table_lost = split.flags.free_table_lost;
            flags_.spare_watch = static_cast<std::uint8_t>((split.flags.spare_watch & ~ctl_refused_on) |
                                                           (flags_.spare_watch & ctl_refused_on));
            packed_.quarantined &= static_cast<std::uint8_t>(~scope_whole);
            follow_split(&split.map);
        }
        // A buffer in one piece, for a WholeImage of it: a Split without a
        // window. False when there is no memory for it.
        XBUFFER_DETAIL_COLD bool open_copy() noexcept {
            void* const memory = std::malloc(sizeof(Split));
            if (!memory) return false;
            Split* const split = ::new (memory) Split;
            split->map.slot_end = split->written[0] = arena()->used_end;
            split->home = buffer_.extent();
            split->core = this;
            split_ = split;
            return true;
        }
        XBUFFER_DETAIL_COLD void close_copy() noexcept {
            Split* const split = split_;
            if (split->map.count != 0) return;
            follow_split(nullptr);
            end_split(split, 0);
        }

#if defined(XBUFFER_STRESS_RELOCATE)
        void stress_poison_block(void* ptr, std::uint32_t bytes) noexcept {
            const auto base = reinterpret_cast<std::uintptr_t>(buffer_.data());
            const auto address = reinterpret_cast<std::uintptr_t>(ptr);
            if (!ptr || bytes == 0 || address < base || address - base >= buffer_.size() ||
                bytes > buffer_.size() - (address - base)) return;
            std::memset(ptr, detail::stress_poison_byte, bytes);
        }
        // Stress mode: every pin scope's end moves the payload, so a plain
        // reference kept past the scope points at released storage. Not
        // while an XBorrowedWire exists: read() may not move borrowed bytes
        // (these builds count the borrows by default, xbuffer_config.hpp).
        void stress_relocate() noexcept {
#if XBUFFER_USE_CHECK
            if (thread_gate_.borrows != 0) return;
#endif
            if (packed_.growth_policy != XGrowPolicy::Relocating || buffer_.empty()) return;
            (void)replace_storage(buffer_.size(), true);
        }
#endif

        XErrc grow_for_room(size_type target, size_type need) noexcept {
            return buffer_.grow_to(target) || buffer_.grow_to(need) ? XErrc::ok : XErrc::out_of_storage;
        }
        XBUFFER_DETAIL_NOINLINE XErrc make_room_slow(size_type need, bool proxy, bool lays_out) noexcept {
            XBUFFER_DETAIL_THREAD_USE(*this, "growing the buffer");
            XBUFFER_DETAIL_CHANGE(*this, "growing the buffer");
            if (need > buffer_.maximum_capacity()) [[unlikely]] return XErrc::capacity_exceeded;
            if (half_free()) [[unlikely]] {
                if (lays_out && layout_pays()) return XErrc::capacity_exceeded;
                note_growth_half_free();
            }
            const size_type limit = buffer_.reservation_limit();
            if (need <= limit) {
                size_type target = need;
                const bool in_place = packed_.growth_policy == XGrowPolicy::InPlace;
                if (in_place ? packed_.pinned : packed_.growth_policy != XGrowPolicy::Explicit) {
                    target = extent_target(need, limit);
                } else if (proxy && !packed_.pinned) {
                    // Reuse accessible bytes only. Keep the exact request
                    // when crossing into another page.
                    const auto cap = (std::min)(limit, buffer_.accessible_bytes());
                    const auto current = buffer_.size();
                    const auto step = !buffer_.is_slot() && need < buffer_.zero_from()
                        ? next_dirty_step() : (std::min)(current, regrow_step);
                    target = (std::max)(need, (std::min)(cap, current + step));
                }
                return grow_for_room(target, need);
            }
            if (!buffer_.movable() && packed_.growth_policy != XGrowPolicy::Relocating) return XErrc::out_of_storage;
            if (packed_.pinned) return window_room(need);
            return move_keeping_touches(need) ? XErrc::ok : XErrc::out_of_storage;
        }
        // replace_storage with the used bytes copied, for growth: the content
        // stays as it was, so a touch log that described it still does and
        // follows to the new epoch (the next touched_only delta compares only
        // what was touched, not everything).
        bool move_keeping_touches(size_type logical) noexcept {
            const std::uint64_t before = m_epoch;
            if (!replace_storage(logical, true)) return false;
            if (touch_log_ && touch_log_->epoch == before) [[unlikely]] touch_log_->epoch = m_epoch;
            return true;
        }

    public:
        /// Experimental: this buffer's maximum becomes `bytes`, for content
        /// that has to grow past it (update() reports the bytes it needs).
        /// Outside pin scopes. Raising it past what storage that does not move
        /// by itself can reach (a pinned slot, or a VM reservation without
        /// Relocating) moves the buffer now, to the storage a buffer created
        /// with the new maximum and this content gets; a movable slot or a
        /// relocating buffer moves on its next growth. Refused (nothing
        /// changed): borrowed in a pin scope;
        /// invalid_argument below the storage's current size (see
        /// shrink_to_fit, relayout) or past the format limit, or for storage
        /// from a pool; out_of_storage when the move fails; invalid_state
        /// inside a transaction (recorded: it rolls back).
        XStatus set_maximum_capacity(std::size_t bytes) {
            if (tx_) [[unlikely]] {
                record_error(XErrc::invalid_state);
                return XStatus(XError{XErrc::invalid_state, "set_maximum_capacity: a transaction is open (it rolls back)"});
            }
            switch (maximum_to(bytes)) {
            case XErrc::ok:
                return XStatus();
            case XErrc::invalid_state:
                return XStatus(XError{XErrc::invalid_state, "set_maximum_capacity: no storage"});
            case XErrc::borrowed:
                return XStatus(XError{XErrc::borrowed, "set_maximum_capacity: inside a pin scope"});
            case XErrc::invalid_argument:
                return XStatus(XError{XErrc::invalid_argument,
                                      "set_maximum_capacity: below the storage's size, past the format limit, "
                                      "or storage from a pool"});
            default:
                return XStatus(XError{XErrc::out_of_storage, "set_maximum_capacity: the move failed; nothing changed"});
            }
        }

    protected:
        // set_maximum_capacity's work: ok, or why not (nothing changed).
        // Storage that cannot reach the new maximum by itself moves now.
        XErrc maximum_to(std::size_t bytes) noexcept {
            if (buffer_.empty()) return XErrc::invalid_state;
            if (packed_.pinned) return XErrc::borrowed;
            if (bytes > MAX_PAYLOAD || bytes < buffer_.size() || buffer_.pool().enabled())
                return XErrc::invalid_argument;
            const size_type old = buffer_.maximum_capacity();
            buffer_.set_maximum(bytes);
            if (bytes > old && !buffer_.movable() && packed_.growth_policy != XGrowPolicy::Relocating &&
                buffer_.reservation_limit() < bytes && !replace_storage(buffer_.size(), true)) {
                buffer_.set_maximum(old);
                return XErrc::out_of_storage;
            }
            return XErrc::ok;
        }
        // A trusted receiver's destination whose maximum is below `needed`
        // (what its sender sent): the maximum becomes the larger of `needed`
        // and twice the current one (at most the format limit). ok, or why
        // not (nothing changed).
        XBUFFER_DETAIL_COLD XErrc raise_maximum_for(size_type needed) noexcept {
            const size_type old = buffer_.maximum_capacity();
            if (needed <= old) return XErrc::capacity_exceeded;  // not a matter of the maximum
            if (needed > MAX_PAYLOAD) return XErrc::capacity_exceeded;
            const size_type doubled = old > MAX_PAYLOAD / 2 ? MAX_PAYLOAD : old * 2;
            return maximum_to(std::max(needed, doubled));
        }

    public:

        // Inside a transaction nothing changes and invalid_state is recorded
        // (it rolls back; its rollback writes the old image into this length).
        void shrink_to_fit() {
            XBUFFER_DETAIL_CHANGE(*this, "shrink_to_fit()");
            if (buffer_.empty() || split()) return;
            if (tx_) [[unlikely]] return record_error(XErrc::invalid_state);
            auto used = used_end_clamped();
            if (used < buffer_.size()) {
                buffer_.resize_logical(used);
            }
        }

        const void* get_address() const { return buffer_.data(); }
        char* data() noexcept { return buffer_.data(); }
        const char* data() const noexcept { return buffer_.data(); }
        std::span<char> get_buffer() noexcept {
            const auto bytes = image_bytes();
            return {const_cast<char*>(bytes.data()), bytes.size()};
        }
        std::span<const char> get_buffer() const noexcept { return image_bytes(); }
        std::string copy_bytes() const {
            const auto bytes = image_bytes();
            return bytes.empty() ? std::string{} : std::string(bytes.data(), bytes.size());
        }
        size_type get_size() const {
            if (split()) [[unlikely]] return split_size();
            return buffer_.size();
        }
        struct WireHole;
        // The image in one piece while this lives, for what reads it whole (a
        // save, a clone, a delta) inside the scope that split the buffer: a
        // copy stands in for the slot. Nothing happens to any other buffer, but
        // see replace_free_blocks_v. False: there is no storage for the copy.
        class WholeImage {
        public:
            explicit WholeImage(const XBufferCore& core) noexcept {
                if (core.split()) [[unlikely]] enter(const_cast<XBufferCore&>(core));
            }
            ~WholeImage() {
                if (split_) [[unlikely]] leave();
            }
            WholeImage(const WholeImage&) = delete;
            WholeImage& operator=(const WholeImage&) = delete;
            explicit operator bool() const noexcept { return ok_; }
            detail::vstatus status() const {
                if (!ok_) [[unlikely]] XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
                return detail::vok();
            }
            // replace_free_blocks_v for an operation that reads core's image.
            // The storage of a pin scope that has no room for the directory
            // gets none while plain references may point into it: the image
            // goes on in a copy with room (its root lies elsewhere). The
            // buffer's own free state then stays incomplete.
            detail::vstatus replace_free_blocks_v(XBufferCore& core, const std::vector<WireHole>& holes, bool* listed) {
                bool done = core.replace_free_blocks_done(holes);
                if (!done && core.packed_.pinned && !core.tx_ && core.arena()) {
                    const std::uint64_t need = core.arena()->used_end + directory_room(holes);
                    if (need <= core.buffer_.maximum_capacity()) {
                        ok_ = enter_larger(core, static_cast<size_type>(need));
                        XBUFFER_VTRY(status());
                        done = core.buffer_.grow_to(static_cast<size_type>(need)) && core.replace_free_blocks_done(holes);
                    }
                }
                return directory_status_v(done, listed);
            }

        private:
            XBUFFER_DETAIL_COLD void enter(XBufferCore& core, size_type room = 0) noexcept {
                ok_ = core.enter_whole(room);
                if (!ok_) return;
                split_ = core.split_;
                split_->reader = this;
            }
            // A copy of the image that reaches `room` bytes, in place of the
            // pinned storage or of a smaller copy.
            XBUFFER_DETAIL_COLD bool enter_larger(XBufferCore& core, size_type room) noexcept {
                if (split_) {
                    core.leave_whole();
                    std::exchange(split_, nullptr)->reader = nullptr;
                } else if (!core.open_copy()) {
                    return false;
                }
                enter(core, room);
                if (!ok_) core.close_copy();
                return ok_;
            }
            // A host callback may have moved the content; one that replaced
            // it left no state to leave (end_split).
            XBUFFER_DETAIL_COLD void leave() noexcept {
                XBufferCore& core = *split_->core;
                split_->reader = nullptr;
                core.leave_whole();
                split_->whole = detail::VirtualMemoryStorage{};
                core.close_copy();
            }
            friend class XBufferCore;
            Split* split_ = nullptr;  // null: core's image is read where it lies
            bool ok_ = true;
        };
        // The image's bytes. Inside a scope that split the buffer they are a
        // copy, valid until the next read of the image or the scope's end;
        // empty when there is no storage for it.
        XBUFFER_DETAIL_INLINE std::span<const char> image_bytes() const noexcept {
            release_held();
            if (split()) [[unlikely]] return whole_bytes();
            return {buffer_.data(), buffer_.size()};
        }
        XBUFFER_DETAIL_COLD std::span<const char> whole_bytes() const noexcept {
            XBufferCore& self = const_cast<XBufferCore&>(*this);
            if (!self.enter_whole()) return {};
            self.leave_whole();
            const auto& whole = split_state()->whole;
            return {whole.data(), whole.size()};
        }
        // The payload's length counted from data(), and the maximum on the
        // same scale: on a split buffer they reach its last window's end.
        size_type raw_size() const noexcept { return buffer_.size(); }
        // The length of the storage this buffer has outside the scope.
        size_type home_size() const noexcept {
            return split() ? split_state()->home.logical_bytes : buffer_.size();
        }
        size_type raw_maximum() const noexcept { return buffer_.maximum_capacity(); }
        size_type reserved_capacity() const { return buffer_.capacity(); }
        size_type reserved_bytes() const noexcept { return buffer_.reserved_bytes(); }
        size_type accessible_bytes() const noexcept { return buffer_.accessible_bytes(); }

        void swap(XBufferCore& other) noexcept {
            if (this == &other) return;
            XBUFFER_DETAIL_THREAD_USE(*this, "a swap of the buffer");
            XBUFFER_DETAIL_THREAD_USE(other, "a swap of the buffer");
            XBUFFER_DETAIL_CHANGE(*this, "a swap of the buffer");
            XBUFFER_DETAIL_CHANGE(other, "a swap of the buffer");
            if (tx_ || other.tx_) [[unlikely]] {
                tx_abandon();
                other.tx_abandon();
            }
            promote_bare_pin();
            other.promote_bare_pin();
            std::swap(ctl_, other.ctl_);
            // Policy and reset mark follow the content, as one word; the pin
            // flag in it is set again by adopt_ctl below.
            {
                const auto mine = packed_bits();
                set_packed_bits(other.packed_bits());
                other.set_packed_bits(mine);
            }
            quarantine_.swap(other.quarantine_);
            std::swap(refused_need_, other.refused_need_);
            std::swap(split_, other.split_);
            buffer_.swap(other.buffer_);
            // A touch log follows the content (its epoch no longer matches,
            // so it starts over before its next use), and with it the flags:
            // free state, spare watch, the allocator's hooks, typed access.
            touch_log_.swap(other.touch_log_);
            std::swap(flags_, other.flags_);
            // After the payloads swapped: each block names its content's base.
            adopt_ctl();
            other.adopt_ctl();
            owner_record_.swap(other.owner_record_);
            publish_host_owner();
            other.publish_host_owner();
            std::swap(root_key_, other.root_key_);
            advance_epoch();
            other.advance_epoch();
            if (spare_list_ || other.spare_list_) [[unlikely]] swap_spare_lists(other);
            // No record is written: after the two swaps each record is again
            // its payload's, and the owner comes from the host header
            // (record_owner). A record is heap memory nothing else touches on
            // hot paths; writing it here would cost a page fault per buffer
            // under memory pressure.
        }

        friend void swap(XBufferCore& a, XBufferCore& b) noexcept { a.swap(b); }

        size_type get_free_memory() const {
            if (buffer_.empty()) return 0;
            if (split()) return inband_free_bytes();
            size_type used = used_end_clamped();
            size_type tail = buffer_.size() > used ? buffer_.size() - used : 0;
            return tail + static_cast<size_type>(inband_free_bytes());
        }

        arena_header* arena() noexcept {
            if (buffer_.size() < sizeof(arena_header)) return nullptr;
            return std::launder(reinterpret_cast<arena_header*>(buffer_.data()));
        }

        const arena_header* arena() const noexcept {
            if (buffer_.size() < sizeof(arena_header)) return nullptr;
            return std::launder(reinterpret_cast<const arena_header*>(buffer_.data()));
        }

        // The header of an owner known to hold an arena (its root key is set).
        const arena_header* arena_unchecked() const noexcept {
            return std::launder(reinterpret_cast<const arena_header*>(buffer_.data()));
        }
        arena_header* arena_unchecked() noexcept {
            return std::launder(reinterpret_cast<arena_header*>(buffer_.data()));
        }

        // The root object is the image's first block, at root_at: there is
        // one when the image holds a block of T's size past the header.
        template <typename T>
        T* find_root_storage() noexcept {
            const auto* sm = arena();
            return sm && sm->used_end >= root_at + sizeof(T) ? object_at_offset<T>(root_at) : nullptr;
        }

        // The root object of an image known to hold one (used_end >= root_at
        // + sizeof(T), checked by the caller): at root_at.
        template <typename T>
        XBUFFER_DETAIL_INLINE T* root_storage_unchecked() noexcept {
            static_assert(alignof(T) <= 8);
            return std::launder(reinterpret_cast<T*>(buffer_.data() + root_at));
        }

        template <typename T>
        const T* find_root_storage() const noexcept {
            const auto* sm = arena();
            return sm && sm->used_end >= root_at + sizeof(T) ? object_at_offset_const<T>(root_at) : nullptr;
        }

        // BindType false: the caller keeps the root key, which already
        // names the root (XUntypedBuffer::reset<T>()'s same-type path).
        template <typename T, bool BindType = true, typename... Args>
        XBUFFER_DETAIL_INLINE T* construct_root_storage(Args&&... args) {
            T* result = construct_root_object<T>(std::forward<Args>(args)...);
            if constexpr (BindType) bind_root<T>();
            return result;
        }

        // A root type's key: one writable static per type (so no linker
        // folds two), whose address names the type. `named`: the type has a
        // schema name, so the header holds its fingerprint. `relayout`: the
        // type's relayout<T>() for code that knows only the key (a proxy at
        // the maximum, relayout_for_growth).
        struct RootKey {
            bool named;
            detail::RelayoutRoot relayout;
            // Fixes the heads of a split buffer's copy (write_whole). Null for
            // a type with an undescribed record inside: its buffer cannot split.
            detail::MergeHeads merge;
        };
        template <typename T>
        static const RootKey* root_key_of() noexcept {
            return root_key_for<std::remove_cv_t<T>>();
        }
        template <typename T>
        static const RootKey* root_key_for() noexcept {
            // (constinit: a guard would be tested on every root access.)
            constinit static RootKey key{has_schema_name_v<T>, detail::relayout_of<T>(), detail::merge_of<T>()};
            return &key;
        }

        // T's key in this buffer: a buffer whose root type is known only at
        // run time holds its own (xbuffer_runtime_root.hpp).
        template <typename T>
        const RootKey* root_key_here() const noexcept {
            if constexpr (detail::runtime_root_v<T>) return runtime_root_key();
            else return root_key_of<T>();
        }
        const RootKey* runtime_root_key() const noexcept;

        // root_key_ is T's. That implies typed root access: the verified
        // save and root lookups skip the access check. Builds without NDEBUG
        // check every state change keeps it.
        template <typename T>
        bool root_is() const noexcept {
            const bool is = root_key_ == root_key_here<T>();
#if !defined(NDEBUG)
            if (is && !flags_.typed_root_access_allowed) [[unlikely]] root_key_without_access();
#endif
            return is;
        }
#if !defined(NDEBUG)
        [[noreturn]] XBUFFER_DETAIL_COLD static void root_key_without_access() noexcept {
            detail::fatal(XErrc::invalid_state, "XBufferCore: a root key is set without typed root access");
        }
#endif
        bool root_bound() const noexcept { return root_key_ != nullptr; }
        // The bound root type has a schema name.
        bool root_named() const noexcept { return root_key_ && root_key_->named; }
        template <typename T>
        void bind_root() noexcept { root_key_ = root_key_here<T>(); }

    public:
        // A free range of the image: a free block or the free directory.
        struct WireHole {
            std::uint32_t offset = 0;
            std::uint32_t bytes = 0;
        };
        static_assert(sizeof(WireHole) == 8);

        // The image header's layout (docs/WIRE_FORMAT.md). image_magic is
        // 'X' 'O' 3 0 (the format version) followed by the header size.
        static_assert(sizeof(arena_header) == 40 && offsetof(arena_header, schema_hash) == 8 &&
                      offsetof(arena_header, root_type_id) == 16 && offsetof(arena_header, used_end) == 24 &&
                      offsetof(arena_header, extent_count) == 28 && offsetof(arena_header, free_dir) == 32 &&
                      offsetof(arena_header, free_bytes) == 36);
        static constexpr std::uint8_t image_format_major = 3;
        static constexpr std::uint8_t image_format_minor = 0;
        static constexpr std::uint64_t image_magic = 0x4F58u | (std::uint64_t(image_format_major) << 16) |
                                                     (std::uint64_t(image_format_minor) << 24) |
                                                     (std::uint64_t(sizeof(arena_header)) << 32);
        // The root object's offset: right past the header.
        static constexpr std::uint32_t root_at = sizeof(arena_header);

        // The header of an image of `used` bytes whose payload is written in
        // place (a key delta): no free block until the caller records them.
        static void write_image_header(char* base, std::uint64_t used, std::uint64_t schema_hash,
                                       std::uint64_t root_type_id) noexcept {
            arena_header header{};
            header.magic = image_magic;
            header.schema_hash = schema_hash;
            header.root_type_id = root_type_id;
            header.used_end = static_cast<std::uint32_t>(used);
            std::memcpy(base, &header, sizeof(header));
        }

        // Host owner of a payload base, read from the host header just
        // before the payload (on its first page); no registry or TLS lookup.
        static XBufferCore& owner_from_arena(const void* arena) {
            auto* owner = owner_from_arena_noexcept(arena);
            if (!owner) XBUFFER_THROW(XException(XErrc::invalid_state, "arena owner lookup failed"));
            return *owner;
        }
        static XBufferCore* owner_from_arena_noexcept(const void* arena) noexcept {
            if (!arena) return nullptr;
            return *reinterpret_cast<XBufferCore* const*>(
                static_cast<const char*>(arena) - sizeof(void*));
        }

        // ---- Allocator --------------------------------------------------
        // `bytes` is a nonzero multiple of 8; the state is in the payload
        // (in-band allocator below). A block is never larger than requested,
        // so each live extent is the size its owner derives from its head. A
        // small request at alignment <= 8 is decided inline
        // (try_allocate_small: exact-size free block, or a bump inside the
        // extent); others take the general path, with the same placement
        // (exact size, smallest larger block split, bump).
        XBUFFER_DETAIL_INLINE void* allocate_block(std::uint32_t bytes, std::size_t alignment,
                                                        bool allow_growth = true) {
            XBUFFER_DETAIL_THREAD_USE(*this, "an allocation (a container or string that grows)");
            XBUFFER_DETAIL_CHANGE(*this, "an allocation (a container or string that grows)");
            if (bytes != 0 && (bytes & 7u) == 0 && bytes <= small_block_max &&
                alignment - 1u < 8u && (alignment & (alignment - 1u)) == 0) [[likely]] {
                if (void* block = try_allocate_small(bytes)) [[likely]] return block;
            }
            return allocate_block_general(bytes, alignment, allow_growth);
        }

        // The largest block size allocate_block and retire_block decide inline.
        static constexpr std::uint32_t small_block_max = 4096;

        // allocate_block's inline outcomes for a small request (multiple of 8
        // up to small_block_max, alignment <= 8): the block, or null for the
        // general path.
        XBUFFER_DETAIL_INLINE void* try_allocate_small(std::uint32_t bytes) noexcept {
            return inband_allocate_small(bytes);
        }

        // allocate_block for a string's first block: `bytes` is
        // block_bytes_of(n), n > 0, alignment 1. When no hole can hold it (none
        // is recorded in a message built anew after a reset) it is the bump
        // without the checks the contract settles; otherwise null, and the
        // caller takes allocate_block (same placement). The caller found the
        // payload, so used_end lies in [min_payload_size(), size()]: one compare.
        // SizeChecked false: bytes <= small_block_max is known.
        template <bool SizeChecked = true>
        XBUFFER_DETAIL_INLINE void* try_bump_first(std::uint32_t bytes) noexcept {
            XBUFFER_DETAIL_CHANGE(*this, "an allocation (a container or string that grows)");
            if constexpr (SizeChecked)
                if (bytes > small_block_max) return nullptr;
            char* const data = buffer_.data();
            auto* const sm = std::launder(reinterpret_cast<arena_header*>(data));
            // No free block is larger than all of them together: with fewer
            // free bytes than asked for, only the tail is left.
            if (inband_word(data + inband_bytes_at) >= bytes) return nullptr;
            // used_end is 8-aligned (every image's is: see
            // check_reinit_payload), and so is the payload base.
            const std::uint64_t start = sm->used_end;
            if (start + bytes > buffer_.size() || split_due()) [[unlikely]] return nullptr;
            sm->used_end = static_cast<std::uint32_t>(start + bytes);
            return payload_byte_address(static_cast<size_type>(start));
        }
        // publish_first_block's bump from the payload base the caller's owner
        // lookup returned, so the owner's buffer pointer is not read again.
        XBUFFER_DETAIL_INLINE void* try_bump_first_at(char* data, std::uint32_t bytes) noexcept {
            XBUFFER_DETAIL_CHANGE(*this, "an allocation (a container or string that grows)");
            auto* const sm = std::launder(reinterpret_cast<arena_header*>(data));
            if (inband_word(data + inband_bytes_at) >= bytes) return nullptr;
            const std::uint64_t start = sm->used_end;
            if (start + bytes > buffer_.size() || split_due()) [[unlikely]] return nullptr;
            sm->used_end = static_cast<std::uint32_t>(start + bytes);
            return data + start;
        }

        // The last block, which has no room to grow where it lies in a pin
        // scope, goes on in a new window: at the image offset it has, so the
        // image is as if it had grown in place (left behind it would count
        // toward the maximum). A copy: the old bytes stay readable, in no part
        // any more. `head` is the distance of the container that holds it.
        // Not for a block with heads in it, whose copy would hold them twice.
        // The window has room for `new_bytes`. Null: none, nothing changed.
        XBUFFER_DETAIL_COLD char* carry_tail(const void* block, std::uint32_t old_bytes,
                                                                     std::uint32_t new_bytes,
                                                                     std::int32_t& head) noexcept {
            const auto at = static_cast<std::uint32_t>(static_cast<const char*>(block) - buffer_.data());
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
            if (holds_carried(old_bytes, new_bytes)) return nullptr;
#endif
            if (open_window(new_bytes, at) != XErrc::ok) return nullptr;
            char* const to = buffer_.data() + arena()->used_end;
            std::memcpy(to, block, old_bytes);
            arena()->used_end += old_bytes;
            head = static_cast<std::int32_t>(to - reinterpret_cast<const char*>(&head));
            return to;
        }
        // Whether `bytes` more at the end of the blocks leave the storage of
        // the open pin scope (its slot, or its last window) for a new window.
        XBUFFER_DETAIL_COLD bool leaves_scope_storage(size_type bytes) noexcept {
            if (!packed_.pinned || !splits()) return false;
            const size_type need = used_end_clamped() + bytes;
            return split_due() || (need > buffer_.size() && need > buffer_.reservation_limit() && !extend_window(need));
        }
        // Whether [block, block + bytes) is the last block.
        bool ends_blocks(const void* block, std::uint32_t bytes) const noexcept {
            return static_cast<std::uint64_t>(static_cast<const char*>(block) - buffer_.data()) + bytes == arena()->used_end;
        }

        // The last block grown: where it lies, or, when a pin scope's storage
        // ends there and `head` is given, in a new window (carry_tail). Null:
        // another block, or no room.
        XBUFFER_DETAIL_INLINE void* try_expand_block(void* ptr, std::uint32_t old_bytes, std::uint32_t new_bytes,
                                                     std::int32_t* head = nullptr) {
            XBUFFER_DETAIL_THREAD_USE(*this, "an allocation (a container or string that grows)");
            XBUFFER_DETAIL_CHANGE(*this, "an allocation (a container or string that grows)");
            if (!ptr || buffer_.empty() || old_bytes == 0 || new_bytes == 0 ||
                ((old_bytes | new_bytes) & 7u) != 0 || new_bytes > MAX_PAYLOAD) return nullptr;
            const auto base = reinterpret_cast<std::uintptr_t>(buffer_.data());
            const auto address = reinterpret_cast<std::uintptr_t>(ptr);
            if (address < base || address - base >= buffer_.size()) return nullptr;
            const auto offset = static_cast<size_type>(address - base);
            if (std::uint64_t(offset) + old_bytes != arena()->used_end) return nullptr;
            if (new_bytes <= old_bytes) return ptr;
#if defined(XBUFFER_STRESS_RELOCATE)
            // Stress mode: a Relocating buffer's container always regrows
            // into a fresh block (the old one poisoned), as std::vector
            // would.
            if (packed_.growth_policy == XGrowPolicy::Relocating) return nullptr;
#endif
            if (split_due() || new_bytes > MAX_PAYLOAD - offset || !ensure_allocation_extent(offset + new_bytes)) [[unlikely]] {
                if (!head || !packed_.pinned) return nullptr;
                ptr = carry_tail(ptr, old_bytes, new_bytes, *head);
                if (!ptr) return nullptr;
            }
            arena()->used_end += new_bytes - old_bytes;
            return ptr;
        }

        // ptr/bytes is exactly one live block, or a run of adjacent live
        // blocks released together (subtree retirement); only free blocks
        // are recorded. A small block in range is recorded inline
        // (inband_retire_small). Hold false: not held in the scope either.
        template <bool Hold = true>
        XBUFFER_DETAIL_INLINE void retire_block(void* ptr, std::uint32_t bytes) noexcept {
#if defined(XBUFFER_STRESS_RELOCATE)
            // Stress mode: a retired block is poisoned, in a pin scope too (a
            // reference the container's own rules invalidated reads garbage).
            if (packed_.growth_policy == XGrowPolicy::Relocating) stress_poison_block(ptr, bytes);
#endif
            // Inside a pin scope a retired block is not reused until the
            // scope closes: plain references into it stay harmless.
            if constexpr (detail::pin_quarantine)
                if (packed_.pinned) [[unlikely]] return quarantine_block(ptr, bytes);
#if defined(XBUFFER_DETAIL_SLOT_ASAN)
            if constexpr (Hold && !detail::pin_quarantine)
                if (packed_.pinned && hold_block(ptr, bytes)) return;
#endif
            // One compare tests the range: a ptr below the base wraps past
            // size() (no block crosses a payload's start: the host header
            // lies before it; null is pages below).
            const std::uint64_t at = reinterpret_cast<std::uintptr_t>(ptr) -
                                     reinterpret_cast<std::uintptr_t>(buffer_.data());
            if (bytes != 0 && (bytes & 7u) == 0 && bytes <= small_block_max &&
                at + bytes <= buffer_.size()) [[likely]]
                return inband_retire_small(ptr, bytes, static_cast<std::uint32_t>(at));
            retire_block_general(ptr, bytes);
        }

        // ---- In-band allocator --------------------------------------------
        // The allocator's state is payload bytes, so a copy of the payload carries it. Free blocks of one size
        // form a stack linked through their first 4 bytes (offset of the next, 0 for the last); the rest of a
        // free block is zero. The directory, a payload block, holds the stack heads sorted by size:
        //   u32 n, u32 cap, cap entries {u32 bytes, u32 head}
        // Entries past n are {inband_end, 0} and n < cap, so a scan needs no bound; an emptied size keeps its
        // entry (head 0). The header holds the directory's offset (free_dir at 32; 0: no free block) and the
        // free bytes (at 36). The first retirement makes the directory (in the retired block when it holds 8
        // entries, else at the payload's end). A full directory drops its empty entries when at most half hold a
        // block, else moves to twice the entries. Placement: exact size, smallest larger block (split), end of
        // the payload. No host allocation, storage grows in place only: a block that cannot be recorded is
        // lost and the free state marked incomplete (flags_.free_table_lost).
        static constexpr std::size_t inband_dir_at = 32;
        static constexpr std::size_t inband_bytes_at = 36;
        static constexpr std::uint32_t inband_end = 0xFFFFFFFFu;  // an unused entry's size
        static constexpr std::uint32_t inband_first_cap = 8;        // a directory at the end
        static constexpr std::uint32_t inband_hosted_cap_min = 4;   // one inside a retired block
        static constexpr std::uint32_t inband_hosted_cap_max = 8;
        // The fewest entries of a directory: inband_add_class keeps an unused
        // entry after an insertion only from two up (a full one-entry
        // directory holds no block, so compacting frees nothing). The library
        // makes and the checks require at least this.
        static constexpr std::uint32_t inband_dir_cap_min = 2;
        static_assert(inband_first_cap >= inband_dir_cap_min && inband_hosted_cap_min >= inband_dir_cap_min);
        static constexpr std::uint32_t inband_dir_bytes(std::uint32_t cap) noexcept { return 8u + 8u * cap; }
        // A loaded directory's cap matches its block (no 32-bit wrap: the
        // entries the check reads lie inside the block).
        static constexpr bool inband_dir_spans(std::uint32_t cap, std::uint32_t bytes) noexcept {
            return 8u + 8u * std::uint64_t(cap) == bytes;
        }

        static XBUFFER_DETAIL_INLINE std::uint32_t inband_word(const char* at) noexcept {
            std::uint32_t value;
            std::memcpy(&value, at, sizeof(value));
            return value;
        }
        static XBUFFER_DETAIL_INLINE void inband_set(char* at, std::uint32_t value) noexcept {
            std::memcpy(at, &value, sizeof(value));
        }

        // Directory d's first entry of at least `bytes` (an unused one when
        // none): four entries per step (the unused entry ends the scan),
        // after a binary search over more than 16 used ones.
        static XBUFFER_DETAIL_INLINE std::uint32_t* inband_find(std::uint32_t* d, std::uint32_t bytes) noexcept {
            std::uint32_t* e = d + 2;
            if (std::uint32_t n = d[0]; n > 16u) [[unlikely]] {
                do {
                    const std::uint32_t half = n / 2u;
                    if (e[2u * (half - 1u)] < bytes) e += 2u * half;
                    n -= half;
                } while (n > 16u);
            }
            for (;; e += 8) {
                if (e[0] >= bytes) return e;
                if (e[2] >= bytes) return e + 2;
                if (e[4] >= bytes) return e + 4;
                if (e[6] >= bytes) return e + 6;
            }
        }

        // A directory of `cap` entries at `at`, n of them (already there) in
        // use: its header and the unused entries.
        static void inband_dir_init(char* at, std::uint32_t n, std::uint32_t cap) noexcept {
            inband_set(at, n);
            inband_set(at + 4, cap);
            constexpr std::uint64_t unused = detail::word_of(inband_end, 0);  // {inband_end, 0}
            for (std::uint32_t k = n; k < cap; ++k) std::memcpy(at + 8u + 8u * k, &unused, sizeof(unused));
        }

        // In-band try_allocate_small: the exact size's head; else a larger size
        // split (out of line); else a bump in the extent. Null for the general
        // path.
        XBUFFER_DETAIL_INLINE void* inband_allocate_small(std::uint32_t bytes) noexcept {
            if (buffer_.size() < sizeof(arena_header)) [[unlikely]] return nullptr;
            char* const base = buffer_.data();
            if (const std::uint32_t dir = inband_word(base + inband_dir_at); dir != 0) {
                std::uint32_t* const e = inband_find(reinterpret_cast<std::uint32_t*>(base + dir), bytes);
                if (const std::uint32_t offset = e[1]; e[0] == bytes && offset != 0) [[likely]] {
                    if (alloc_hooked()) [[unlikely]] {
                        if (tx_) [[unlikely]] return inband_take_exact_tx(e, offset, bytes);
                        inband_take_head(base, e, offset, bytes);
                        if (touch_log_) inband_log(offset, 4u);
                        return base + offset;
                    }
                    inband_take_head(base, e, offset, bytes);
                    return base + offset;
                }
                // The first larger size whose stack holds a block: split.
                std::uint32_t* f = e;
                while (f[1] == 0 && f[0] != inband_end) f += 2;
                if (f[1] != 0) return inband_split(f, bytes);
            }
            // No free block of the size or larger: try_allocate_small's bump.
            auto* const sm = std::launder(reinterpret_cast<arena_header*>(base));
            const std::uint64_t start = sm->used_end;
            if (((reinterpret_cast<std::uintptr_t>(base) + start) & 7u) == 0 &&
                start + bytes <= buffer_.size() && !split_due()) [[likely]] {
                sm->used_end = static_cast<std::uint32_t>(start + bytes);
                return base + start;
            }
            return nullptr;
        }

        // The head `offset` of entry e (`bytes` each) taken.
        XBUFFER_DETAIL_INLINE static void inband_take_head(char* base, std::uint32_t* e, std::uint32_t offset,
                                                           std::uint32_t bytes) noexcept {
            e[1] = inband_word(base + offset);
            inband_set(base + offset, 0);
            inband_set(base + inband_bytes_at, inband_word(base + inband_bytes_at) - bytes);
        }
        // inband_allocate_small's exact take in a transaction, which saves
        // first (a tail call, so the inline path keeps no value across it;
        // a touch log records the write set at commit).
        XBUFFER_DETAIL_NOINLINE void* inband_take_exact_tx(std::uint32_t* e, std::uint32_t offset,
                                                           std::uint32_t bytes) noexcept {
            char* const base = buffer_.data();
            tx_->save_free(base, offset, bytes);
            inband_take_head(base, e, offset, bytes);
            return base + offset;
        }

        // The head of entry e (a size of at least `bytes` whose stack holds
        // a block): taken, its tail beyond `bytes` freed again. One test of
        // the hooks; the path without them tests nothing else.
        XBUFFER_DETAIL_NOINLINE void* inband_split(std::uint32_t* e, std::uint32_t bytes) noexcept {
            if (alloc_hooked()) [[unlikely]] return inband_split_hooked(e, bytes);
            return inband_split_as<false>(e, bytes);
        }
        // (A touch log alone needs no saved registers here: the
        // transaction's saves are a call of their own.)
        XBUFFER_DETAIL_NOINLINE void* inband_split_hooked(std::uint32_t* e, std::uint32_t bytes) noexcept {
            if (tx_) [[unlikely]] return inband_split_tx(e, bytes);
            return inband_split_as<true>(e, bytes);
        }
        XBUFFER_DETAIL_NOINLINE void* inband_split_tx(std::uint32_t* e, std::uint32_t bytes) noexcept {
            return inband_split_as<true>(e, bytes);
        }
        template <bool Hooked>
        XBUFFER_DETAIL_INLINE void* inband_split_as(std::uint32_t* e, std::uint32_t bytes) noexcept {
            char* const base = buffer_.data();
            const std::uint32_t offset = e[1], found = e[0];
            // (A transaction saves the part taken and the tail's header; the
            // rest of the tail stays zero.)
            if constexpr (Hooked)
                if (tx_) tx_save_free(offset, found > bytes ? bytes + 8u : found);
            e[1] = inband_word(base + offset);
            inband_set(base + offset, 0);
            inband_set(base + inband_bytes_at, inband_word(base + inband_bytes_at) - found);
            if constexpr (Hooked)
                if (touch_log_) inband_log(offset, 4u);
            // The tail becomes a free block: clear its header first (a
            // wire load writes only each block's own).
            if (found > bytes) {
                std::memset(base + offset + bytes, 0, 8);
                inband_push_zeroed<Hooked>(offset + bytes, found - bytes, 8u);
            }
            return base + offset;
        }

        // Whether a free block takes a request of `bytes` (alignment <= 8).
        bool holds_free_block(std::uint32_t bytes) const noexcept {
            const char* const base = buffer_.data();
            const std::uint32_t dir = inband_word(base + inband_dir_at);
            if (dir == 0) return false;
            const std::uint32_t* e = inband_find(reinterpret_cast<std::uint32_t*>(const_cast<char*>(base) + dir), bytes);
            while (e[1] == 0 && e[0] != inband_end) e += 2;
            return e[1] != 0;
        }

        // A block of the allocate_block_general request from the directory,
        // or null (allocate_block_general then bumps).
        void* inband_take(std::uint32_t bytes) noexcept {
            char* const base = buffer_.data();
            const std::uint32_t dir = inband_word(base + inband_dir_at);
            if (dir == 0) return nullptr;
            std::uint32_t* e = inband_find(reinterpret_cast<std::uint32_t*>(base + dir), bytes);
            while (e[1] == 0 && e[0] != inband_end) e += 2;
            return e[1] == 0 ? nullptr : inband_split(e, bytes);
        }

        // In-band retire_block of a small block in range: cleared (M3),
        // pushed on its size's stack; a new size takes inband_add_class.
        // One test of the hooks on the path without them; a touch log
        // records inline, as the take above.
        XBUFFER_DETAIL_INLINE void inband_retire_small(void* ptr, std::uint32_t bytes, std::uint32_t offset) noexcept {
            if (alloc_hooked()) [[unlikely]] {
                if (tx_) [[unlikely]] return inband_retire_small_tx(ptr, bytes, offset);
                zero_retired(ptr, bytes);
                return inband_push_zeroed<true>(offset, bytes, bytes);
            }
            zero_retired(ptr, bytes);
            inband_push_zeroed<false>(offset, bytes, bytes);
        }
        // In a transaction, which saves first (a tail call, as above).
        XBUFFER_DETAIL_NOINLINE void inband_retire_small_tx(void* ptr, std::uint32_t bytes,
                                                            std::uint32_t offset) noexcept {
            tx_->save_free(buffer_.data(), offset, bytes);
            zero_retired(ptr, bytes);
            inband_push_zeroed<true>(offset, bytes, bytes);
        }

        // Records a free block whose bytes are all zero; its first `changed`
        // bytes were just written (a touch log records them). Hooked false:
        // the caller found no hooks (alloc_hooked()).
        template <bool Hooked = true>
        XBUFFER_DETAIL_INLINE void inband_push_zeroed(std::uint32_t offset, std::uint32_t bytes,
                                                      std::uint32_t changed) noexcept {
            char* const base = buffer_.data();
            if (const std::uint32_t dir = inband_word(base + inband_dir_at); dir != 0) [[likely]] {
                std::uint32_t* const e = inband_find(reinterpret_cast<std::uint32_t*>(base + dir), bytes);
                if (e[0] == bytes) [[likely]] {
                    inband_set(base + offset, e[1]);
                    e[1] = offset;
                    inband_set(base + inband_bytes_at, inband_word(base + inband_bytes_at) + bytes);
                    if constexpr (Hooked)
                        if (touch_log_) [[unlikely]] inband_log(offset, changed);
                    return;
                }
            }
            inband_add_class<Hooked>(offset, bytes, changed);
        }

        // inband_push_zeroed for a size the directory has no entry for (or
        // with no directory yet).
        template <bool Hooked>
        XBUFFER_DETAIL_NOINLINE void inband_add_class(std::uint32_t offset, std::uint32_t bytes,
                                                      std::uint32_t changed) noexcept {
            // Whatever happens below, the block's changed bytes and the
            // directory are recorded for a touch log at the end.
            struct Log {
                XBufferCore* core;
                std::uint32_t offset, changed;
                ~Log() {
                    if constexpr (Hooked)
                        if (core->touch_log_) [[unlikely]] core->inband_log(offset, changed);
                }
            } const log{this, offset, changed};
            char* const base = buffer_.data();
            std::uint32_t dir = inband_word(base + inband_dir_at);
            if (dir == 0) {
                std::uint32_t cap;
                if (bytes >= inband_dir_bytes(inband_hosted_cap_min)) {
                    // The block's end holds the directory (its start stays
                    // the free block, where a split takes its head).
                    cap = (std::min)((bytes - 8u) / 8u, inband_hosted_cap_max);
                    bytes -= inband_dir_bytes(cap);
                    dir = offset + bytes;
                    // (A transaction saved only the head of a split's tail.)
                    if constexpr (Hooked)
                        if (tx_) [[unlikely]] tx_->save(base, dir, inband_dir_bytes(cap));
                } else {
                    cap = inband_first_cap;
                    dir = inband_bump(inband_dir_bytes(cap));
                    if (dir == 0) return inband_lose();
                }
                inband_dir_init(base + dir, 0, cap);
                inband_set(base + inband_dir_at, dir);
                if (bytes == 0) return;
            }
            auto* d = reinterpret_cast<std::uint32_t*>(base + dir);
            if (d[0] + 1u == d[1]) {
                // Full: drop the empty entries when at most half hold a
                // block, else double. About half are free after.
                const std::uint32_t n = d[0], cap = d[1];
                std::uint32_t live = 0;
                for (std::uint32_t r = 0; r < n; ++r) live += d[3u + 2u * r] != 0;
                if (live <= n / 2u) {
                    std::uint32_t w = 0;
                    for (std::uint32_t r = 0; r < n; ++r) {
                        if (d[3u + 2u * r] == 0) continue;
                        d[2u + 2u * w] = d[2u + 2u * r];
                        d[3u + 2u * w] = d[3u + 2u * r];
                        ++w;
                    }
                    inband_dir_init(reinterpret_cast<char*>(d), w, cap);
                } else {
                    const std::uint32_t grown = cap * 2u, size = inband_dir_bytes(grown);
                    std::uint32_t at;
                    if (bytes >= size) {
                        // The block's end holds the new directory.
                        bytes -= size;
                        at = offset + bytes;
                        if constexpr (Hooked)
                            if (tx_) [[unlikely]] tx_->save(base, at, size);
                    } else {
                        at = inband_bump(size);
                        if (at == 0) return inband_lose();
                    }
                    auto* const nd = reinterpret_cast<std::uint32_t*>(base + at);
                    for (std::uint32_t k = 2; k < 2u + 2u * n; ++k) nd[k] = d[k];
                    inband_dir_init(base + at, n, grown);
                    inband_set(base + inband_dir_at, at);
                    // The old directory's block becomes free.
                    const std::uint32_t old_bytes = inband_dir_bytes(cap);
                    for (std::uint32_t k = 0; k < old_bytes / 4u; ++k) d[k] = 0;
                    inband_push_zeroed<Hooked>(dir, old_bytes, old_bytes);
                    d = nd;
                    if (bytes == 0) return;
                }
            }
            std::uint32_t* const e = inband_find(d, bytes);
            if (e[0] == bytes) {
                // The size came in with the old directory's block.
                inband_set(base + offset, e[1]);
                e[1] = offset;
            } else {
                // The entries from e (and the first unused one) move up one.
                for (std::uint32_t* p = d + 2u + 2u * d[0]; p != e; p -= 2) {
                    p[0] = p[-2];
                    p[1] = p[-1];
                }
                e[0] = bytes;
                e[1] = offset;
                ++d[0];
            }
            inband_set(base + inband_bytes_at, inband_word(base + inband_bytes_at) + bytes);
        }

        // The allocator wrote image bytes [at, at + bytes), the header's
        // free_dir and free_bytes, and the directory: log them for a delta
        // from touch marks (header words and directory once per period,
        // again after the directory moved).
        XBUFFER_DETAIL_NOINLINE void inband_log(std::uint32_t at, std::uint32_t bytes) noexcept {
            if (tx_) return;  // a transaction's commit touches its write set
            detail::DeltaTouchLog& log = *touch_log_;
            const char* const base = buffer_.data();
            const std::uint32_t dir = inband_word(base + inband_dir_at);
            if (log.dir_at != dir) {
                log.add(static_cast<std::uint32_t>(inband_dir_at), 8u);
                if (dir != 0) log.add(dir, inband_dir_bytes(inband_word(base + dir + 4u)));
                log.dir_at = dir;
            }
            if (bytes != 0) log.add<true>(at, bytes);
        }
        // The free state was rewritten as a whole: a touch log no longer
        // says what changed.
        void inband_log_lost() noexcept {
            if (touch_log_) [[unlikely]] touch_log_->lose();
        }

        // `bytes` at the end of the payload (a directory, fully written by
        // its writer). Retirements run inside container operations that hold
        // payload pointers, so this grows in place only (in a pin scope into
        // a window too), as the policy allows. 0 when they do not fit.
        std::uint32_t inband_bump(std::uint32_t bytes) noexcept {
            auto* const sm = arena();
            std::uint64_t start = sm->used_end;
            if ((start & 7u) != 0) return 0;
            if (start + bytes > buffer_.size()) {
                if (start + bytes > MAX_PAYLOAD || packed_.growth_policy == XGrowPolicy::Explicit) return 0;
                const auto end = static_cast<size_type>(start + bytes);
                const size_type maximum = buffer_.reservation_limit();
                if (end > maximum) {
                    if (!packed_.pinned || window_room(end) != XErrc::ok) return 0;
                    start = sm->used_end;
                } else if (!buffer_.grow_to(extent_target(end, maximum))) {
                    return 0;
                }
            }
            sm->used_end = static_cast<std::uint32_t>(start + bytes);
            return static_cast<std::uint32_t>(start);
        }

        // A free block could not be recorded: save_verified recomputes the
        // free blocks from the live graph (inband_rebuild). So does a delta
        // past its short path, which checks only the touch log's token.
        void inband_lose() noexcept {
            flags_.free_table_lost = true;
            if (touch_log_) touch_log_->token = 0;
        }

        std::uint32_t inband_dir() const noexcept {
            const auto* sm = arena();
            return sm ? inband_word(reinterpret_cast<const char*>(sm) + inband_dir_at) : 0u;
        }
        std::uint32_t inband_free_bytes() const noexcept {
            const auto* sm = arena();
            return sm ? inband_word(reinterpret_cast<const char*>(sm) + inband_bytes_at) : 0u;
        }
        // fn(WireHole) for each free block of at least min_bytes: by size,
        // each size's stack from its head. fn must not change the blocks.
        template <typename Fn>
        void inband_for_each(Fn&& fn, std::uint32_t min_bytes = 0) const {
            const auto* sm = arena();
            if (!sm) return;
            const char* const base = reinterpret_cast<const char*>(sm);
            const std::uint32_t dir = inband_word(base + inband_dir_at);
            if (dir == 0) return;
            const auto* const d = reinterpret_cast<const std::uint32_t*>(base + dir);
            for (std::uint32_t i = 0, n = d[0]; i < n; ++i) {
                const std::uint32_t bytes = d[2u + 2u * i];
                if (bytes < min_bytes) continue;
                for (std::uint32_t at = d[3u + 2u * i]; at != 0; at = inband_word(base + at)) fn(WireHole{at, bytes});
            }
        }
        std::size_t inband_count() const noexcept {
            std::size_t count = 0;
            inband_for_each([&](WireHole) noexcept { ++count; });
            return count;
        }

        // A free-block table (`holes` may be unaligned) whose bytes may
        // already hold a directory of exactly those blocks
        // (replace_free_blocks of a copied buffer). The directory is the
        // entry with a nonzero second word (its capacity): kept, the blocks
        // recorded anew without one (inband_rebuild), or rejected by `check`
        // (at most one directory of at least inband_dir_cap_min entries
        // holding exactly the other entries in stack order).
        enum class inband_adopted { kept, rebuilt, rejected };
        inband_adopted inband_adopt_table(const void* holes, std::size_t count, bool check) noexcept {
            char* const base = buffer_.data();
            const auto* in = static_cast<const char*>(holes);
            const auto entry = [&](std::size_t i) noexcept {
                WireHole hole;
                std::memcpy(&hole, in + i * sizeof(hole), sizeof(hole));
                return hole;
            };
            if (count == 0) {
                inband_set(base + inband_dir_at, 0);
                inband_set(base + inband_bytes_at, 0);
                flags_.free_table_lost = false;
                return inband_adopted::kept;
            }
            std::size_t dir = count;
            std::uint64_t total = 0;
            bool by_offset = true;
            for (std::size_t i = 0; i < count; ++i) {
                const WireHole hole = entry(i);
                total += hole.bytes;
                if (i != 0 && hole.offset <= entry(i - 1u).offset) by_offset = false;
                if (inband_word(base + hole.offset + 4u) == 0) continue;
                // Only the directory (16+ bytes) has a nonzero second word;
                // an 8-byte block with one is rejected, as the load's full
                // check does.
                if (hole.bytes < 16u) {
                    if (check) dir = count + 1u;
                    continue;
                }
                if (dir == count) dir = i;
                else if (check) dir = count + 1u;
            }
            // A rejected table changes nothing (a delta's rollback restores
            // the payload bytes only).
            const auto fail = [] { return inband_adopted::rejected; };
            if (dir == count) {
                // No directory (a sender without the in-band allocator,
                // zero free blocks): record anew; without room the state is
                // incomplete, as after a lost block.
                (void)inband_rebuild(holes, count);
                return inband_adopted::rebuilt;
            }
            if (dir > count) return fail();
            const WireHole directory = entry(dir);
            total -= directory.bytes;
            if (check) {
                const auto* const d = reinterpret_cast<const std::uint32_t*>(base + directory.offset);
                const std::uint32_t n = d[0], cap = d[1];
                if (cap < inband_dir_cap_min || n >= cap || !inband_dir_spans(cap, directory.bytes)) return fail();
                std::uint32_t last = 0;
                for (std::uint32_t k = 0; k < n; ++k) {
                    const std::uint32_t size = d[2u + 2u * k];
                    if (size <= last || (size & 7u) != 0) return fail();
                    last = size;
                }
                for (std::uint32_t k = n; k < cap; ++k)
                    if (d[2u + 2u * k] != inband_end || d[3u + 2u * k] != 0) return fail();
                // Each stack's blocks are table entries: found by binary
                // search on offset, else (a replica's own regions,
                // for_each_free_region order) as the next entries. Each
                // other entry is visited once.
                std::size_t next = 1, budget = count - 1u;
                if (!by_offset && dir != 0) return fail();
                for (std::uint32_t k = 0; k < n; ++k) {
                    const std::uint32_t size = d[2u + 2u * k];
                    for (std::uint32_t at = d[3u + 2u * k]; at != 0; at = inband_word(base + at)) {
                        if (budget == 0) return fail();
                        --budget;
                        WireHole found{};
                        if (by_offset) {
                            std::size_t lo = 0, hi = count;
                            while (lo < hi) {
                                const std::size_t mid = lo + (hi - lo) / 2u;
                                if (entry(mid).offset < at) lo = mid + 1u;
                                else hi = mid;
                            }
                            if (lo == count || lo == dir) return fail();
                            found = entry(lo);
                        } else {
                            found = entry(next++);
                        }
                        if (found.offset != at || found.bytes != size) return fail();
                    }
                }
                if (budget != 0) return fail();
            }
            inband_set(base + inband_dir_at, directory.offset);
            inband_set(base + inband_bytes_at, static_cast<std::uint32_t>(total));
            inband_log_lost();
            flags_.free_table_lost = false;
            return inband_adopted::kept;
        }

        // Free blocks recomputed from the live graph (after an unverified load or a lost block),
        // or a checked table without a matching directory: each cleared and recorded anew. The
        // directory goes first, at the end of the largest block (sized for the table's sizes) or
        // of the payload. False (still lost) when a block cannot be recorded.
        bool inband_rebuild(const void* holes, std::size_t count) noexcept {
            auto* const sm = arena();
            if (!sm) return false;
            char* const base = reinterpret_cast<char*>(sm);
            const auto entry = [&](std::size_t i) noexcept {
                WireHole hole;
                std::memcpy(&hole, static_cast<const char*>(holes) + i * sizeof(hole), sizeof(hole));
                return hole;
            };
            inband_set(base + inband_dir_at, 0);
            inband_set(base + inband_bytes_at, 0);
            inband_log_lost();
            flags_.free_table_lost = false;
            if (count == 0) return true;
            // The distinct sizes, counted up to 32 (more grow the directory).
            std::uint32_t seen[32], sizes = 0;
            std::size_t host = 0;
            std::uint64_t host_bytes = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const WireHole hole = entry(i);
                std::memset(base + hole.offset, 0, hole.bytes);
                if (hole.bytes > host_bytes) host = i, host_bytes = hole.bytes;
                if (sizes < 32u) {
                    std::uint32_t k = 0;
                    while (k < sizes && seen[k] != hole.bytes) ++k;
                    if (k == sizes) seen[sizes++] = static_cast<std::uint32_t>(hole.bytes);
                }
            }
            // Two entries more than the sizes: the host's remainder may be a
            // size of its own, and one entry stays unused.
            const std::uint32_t want = (std::max)(sizes + 2u, inband_first_cap);
            std::uint32_t at = 0, cap = 0, rest = 0;
            if (host_bytes >= inband_dir_bytes(inband_dir_cap_min)) {
                const auto bytes = static_cast<std::uint32_t>(host_bytes);
                cap = (std::min)((bytes - 8u) / 8u, want);
                rest = bytes - inband_dir_bytes(cap);
                at = static_cast<std::uint32_t>(entry(host).offset) + rest;
            } else {
                cap = want;
                at = inband_bump(inband_dir_bytes(cap));
                if (at == 0) return inband_lose(), false;
                host = count;
            }
            inband_dir_init(base + at, 0, cap);
            inband_set(base + inband_dir_at, at);
            if (rest != 0) inband_push_zeroed(at - rest, rest, 0u);
            for (std::size_t i = 0; i < count; ++i) {
                if (i == host) continue;
                const WireHole hole = entry(i);
                inband_push_zeroed(static_cast<std::uint32_t>(hole.offset), static_cast<std::uint32_t>(hole.bytes), 0u);
            }
            return !flags_.free_table_lost;
        }

        // False after a lost free block or an unverified load, until a
        // verified load or save_verified recomputes the free blocks.
        bool free_table_complete() const noexcept { return !flags_.free_table_lost; }
        // split() || !free_table_complete(), or a refused control block, in one test.
        bool image_unsendable() const noexcept {
            constexpr auto either = std::bit_cast<std::uint32_t>(Flags{true, split_on | ctl_refused_on, 0, false});
            return (std::bit_cast<std::uint32_t>(flags_) & either) != 0;
        }
        // Incomplete inside a pin scope: what reads the image completes it
        // first (VerifiedPathsAccess::complete_in_scope_v).
        bool incomplete_in_scope() const noexcept { return flags_.free_table_lost && packed_.pinned; }

        // ---- Spare capacity watch (host only, never on the wire) ---------
        // Spare capacity lies inside live blocks, uncounted by the header's
        // free bytes (a vector grown in place and shrunk leaves no free
        // block). A container of at least spare_watch_min_bytes whose size
        // falls from above a quarter of its capacity to a quarter or below
        // registers its head (note_spare_head). When the free bytes alone
        // keep the image, the automatic emission adds the listed heads' spare
        // (watched_spare_bytes); a head grown back above half, or no longer a
        // head inside used_end, is dropped. The list follows the content and
        // its epoch (reload, reset or a storage replacement drops it). It
        // only steers the choice: both wires are exact.
        static constexpr std::uint32_t spare_watch_min_bytes = 1024;
        static constexpr std::uint32_t spare_watch_slots = 8;
        bool spare_watched() const noexcept { return (flags_.spare_watch & spare_on) != 0; }
        // A complete free state, no watched head, no split and no refused
        // control block: one load and compare.
        bool send_flags_clear() const noexcept {
            std::uint16_t flags;
            std::memcpy(&flags, &flags_, sizeof(flags));
            return flags == 0;
        }
        // A shrink crossed a quarter (the containers' only call): registers
        // the head with the owner of its payload. Cold.
        XBUFFER_DETAIL_COLD static void note_spare_head(const void* head, std::uint32_t elem_bytes) noexcept {
            const char* payload = detail::OwnerMap::payload_of(head);
            XBufferCore* core = owner_from_arena_noexcept(payload);
            if (!core || core->buffer_.data() != payload) return;
            core->note_spare(static_cast<std::uint32_t>(static_cast<const char*>(head) - payload), elem_bytes);
        }
        // Spare bytes of the listed heads now, at most the used bytes;
        // drops stale entries, and the flag with the last.
        XBUFFER_DETAIL_NOINLINE std::uint64_t watched_spare_bytes() noexcept {
            SpareList* list = spare_list_.get();
            if (!list || list->epoch != m_epoch || buffer_.size() < min_payload_size()) {
                drop_spare_watch();
                return 0;
            }
            const std::uint64_t used = used_end_clamped();
            std::uint64_t total = 0;
            std::uint32_t keep = 0;
            for (std::uint32_t i = 0; i < list->count; ++i) {
                SpareList::Entry entry = list->entries[i];
                if (read_spare(buffer_.data(), used, entry)) {
                    total += entry.spare;
                    list->entries[keep++] = entry;
                }
            }
            list->count = keep;
            if (keep == 0) unwatch_spare();
            return total < used ? total : used;
        }
        // Spare of listed heads at offset `outside_from` or later, as last
        // read, at most the used bytes (the emission reads the root object's
        // own heads itself).
        std::uint64_t watched_spare_outside(std::uint64_t outside_from) const noexcept {
            const SpareList* list = spare_list_.get();
            if (!list) return 0;
            std::uint64_t total = 0;
            for (std::uint32_t i = 0; i < list->count; ++i)
                if (list->entries[i].head >= outside_from) total += list->entries[i].spare;
            const std::uint64_t used = used_end_clamped();
            return total < used ? total : used;
        }
        // The free blocks' count walks their stacks; the directory is not a
        // free block (wire_hole_count counts it).
        std::size_t free_block_count() const noexcept { return inband_count(); }
        std::uint64_t free_block_bytes() const noexcept { return inband_free_bytes(); }

        // The free regions: the directory block, then each size's stack (what
        // the full check tiles).
        std::size_t free_region_count() const noexcept { return inband_dir() != 0 ? 1u + inband_count() : 0u; }
        template <typename Fn>
        void for_each_free_region(Fn&& fn) const {
            if (const WireHole dir = free_directory(); dir.bytes != 0) {
                fn(dir);
                inband_for_each(fn);
            }
        }
        // The free directory, a block of its own and the first wire hole:
        // {0, 0} when there is none.
        WireHole free_directory() const noexcept {
            if (const std::uint32_t dir = inband_dir(); dir != 0)
                return WireHole{dir, inband_dir_bytes(inband_word(static_cast<const char*>(get_address()) + dir + 4u))};
            return WireHole{};
        }
        // A free block's allocator bytes: the link, then a zero word that
        // tells it from the directory.
        static constexpr std::uint32_t free_block_header_bytes = 8u;

        // A hint: starts loading the host lines the next allocation or release
        // reads first (owner map entry, owner word, arena header); changes nothing,
        // a no-op without a prefetch builtin. Call it before updating a cold buffer
        // from data still arriving, to overlap those misses with that work.
        void prefetch_for_update() const noexcept {
            const char* const base = buffer_.data();
            if (!base) return;
            XBUFFER_DETAIL_PREFETCH(
                detail::OwnerMap::entry_address(reinterpret_cast<std::uintptr_t>(base)), 0);
            XBUFFER_DETAIL_PREFETCH(base - sizeof(void*), 0);
            XBUFFER_DETAIL_PREFETCH(base, 1);
        }

        // Free blocks by size, each size's stack from its head (inband_for_each).
        template <typename Fn>
        void for_each_free_block(Fn&& fn) const { inband_for_each(fn); }

        // Visits only free blocks of at least min_bytes, in no particular
        // offset order.
        template <typename Fn>
        void for_each_free_block_at_least(std::uint32_t min_bytes, Fn&& fn) const { inband_for_each(fn, min_bytes); }

        static constexpr const char* no_directory_room_message =
            "XBufferCore: no room for the free directory (relayout() makes room)";

        // Replaces the free state with an exact recomputation (after an
        // unverified load or a lost block). A directory holding exactly these
        // blocks is kept, each block cleared past its link; else all are
        // recorded anew.
        void replace_free_blocks(const std::vector<WireHole>& holes) {
            if (!replace_free_blocks_done(holes)) [[unlikely]]
                XBUFFER_THROW(XException(XErrc::capacity_exceeded, no_directory_room_message));
        }
        // replace_free_blocks for the paths that return their failure (the
        // try_* entries, without exceptions too). With `listed` there is no
        // failure: it tells whether the directory found room (a buffer at its
        // maximum whose only free blocks are too small has none).
        detail::vstatus replace_free_blocks_v(const std::vector<WireHole>& holes, bool* listed = nullptr) {
            return directory_status_v(replace_free_blocks_done(holes), listed);
        }

    private:
        static detail::vstatus directory_status_v(bool done, bool* listed) {
            if (listed) *listed = done;
            else if (!done) [[unlikely]]
                XBUFFER_VFAIL(XException, XErrc::capacity_exceeded, no_directory_room_message);
            return detail::vok();
        }
        // The replacement; false when the free state is still incomplete
        // (no room for the directory).
        XBUFFER_DETAIL_INLINE bool replace_free_blocks_done(const std::vector<WireHole>& holes) noexcept {
            // Inside a transaction the replacement writes the image without
            // hooks: the whole image is saved first (rare: only a lost free
            // table is replaced). Without room for that copy the table stays
            // lost.
            if (tx_ && !tx_image()) [[unlikely]] return false;
            const std::uint32_t used = arena() ? arena()->used_end : 0u;
            // The caller goes on to read the image: in a pin scope a directory
            // without room does not split the buffer.
            const std::uint8_t marks = packed_.quarantined;
            if (packed_.pinned) packed_.quarantined |= scope_whole;
            const auto adopted = arena() ? inband_adopt_table(holes.data(), holes.size(), true)
                                         : inband_adopted::rejected;
            if (adopted == inband_adopted::kept) {
                char* const base = buffer_.data();
                const std::uint32_t dir = inband_dir();
                for (const WireHole& hole : holes)
                    if (hole.offset != dir) std::memset(base + hole.offset + 4u, 0, hole.bytes - 4u);
            } else if (adopted == inband_adopted::rejected) {
                (void)inband_rebuild(holes.data(), holes.size());
            }
            // Recorded anew (rebuilt or rejected) without room for the
            // directory: room, then once more.
            if (adopted != inband_adopted::kept && arena() && flags_.free_table_lost) [[unlikely]]
                rebuild_with_room(holes, used);
            if (!(marks & scope_whole)) packed_.quarantined &= static_cast<std::uint8_t>(~scope_whole);
            return arena() && !flags_.free_table_lost;
        }

        // inband_rebuild found no room for a directory: no hole holds one
        // and nothing past the used bytes (a free that could not be recorded
        // either: the allocator's own directory growth stays inside the
        // storage's length, and an explicit buffer's never grows it). The
        // storage gets room for every directory the recomputation may place
        // past the used bytes, as a proxy's growth would (in place, else a
        // movable slot or a relocating buffer moves; not in a pin scope nor
        // past the maximum), and the recomputation runs again. The free
        // state stays incomplete when no room can be made. `used`: the used
        // size before the first try, whose directories placed past it (a
        // later one found no room) are in no hole of `holes`: they go.
        XBUFFER_DETAIL_NOINLINE void rebuild_with_room(const std::vector<WireHole>& holes, std::uint32_t used) noexcept {
            auto* const sm = arena();
            if (sm->used_end > used) {
                std::memset(buffer_.data() + used, 0, sm->used_end - used);
                sm->used_end = used;
            }
            const std::uint64_t room = directory_room(holes);
            // (A pin scope's storage gets none past its end: the caller goes on
            // with a copy, WholeImage::replace_free_blocks_v.)
            if (packed_.pinned && sm->used_end + room > buffer_.reservation_limit()) return;
            if (room > MAX_PAYLOAD || make_room(static_cast<size_type>(room)) != XErrc::ok) return;
            (void)inband_rebuild(holes.data(), holes.size());
        }
        // The bytes past the used ones that hold every directory inband_rebuild
        // may place there. A directory needs an entry per hole size and two
        // spare; each is at most the last one, and they double: twice a
        // directory of twice those entries bounds them.
        static std::uint64_t directory_room(const std::vector<WireHole>& holes) noexcept {
            std::uint32_t seen[64], sizes = 0;
            for (const WireHole& hole : holes) {
                std::uint32_t k = 0;
                while (k < sizes && seen[k] != hole.bytes) ++k;
                if (k < sizes) continue;
                if (sizes == 64u) {
                    sizes = static_cast<std::uint32_t>((std::min<std::size_t>)(holes.size(), MAX_PAYLOAD / 64u));
                    break;
                }
                seen[sizes++] = static_cast<std::uint32_t>(hole.bytes);
            }
            return 2u * std::uint64_t(inband_dir_bytes(2u * (sizes + 2u)));
        }

    private:
        // The general allocation and retirement paths (see allocate_block
        // and retire_block, which decide the common outcomes inline).
        XBUFFER_DETAIL_NOINLINE void* allocate_block_general(std::uint32_t bytes, std::size_t alignment,
                                                             bool allow_growth) {
            if (bytes == 0 || (bytes & 7u) != 0 || bytes > MAX_PAYLOAD || alignment == 0 ||
                (alignment & (alignment - 1)) != 0 || alignment > MAX_PAYLOAD) XBUFFER_THROW(XBadAlloc());
            if (alignment <= 8)
                if (void* reused = inband_take(bytes)) return reused;
            return bump_block(bytes, alignment, allow_growth);
        }

        XBUFFER_DETAIL_NOINLINE void retire_block_general(void* ptr, std::uint32_t bytes) noexcept {
            if (!ptr || bytes == 0 || buffer_.empty()) return;
            const auto base = reinterpret_cast<std::uintptr_t>(buffer_.data());
            const auto address = reinterpret_cast<std::uintptr_t>(ptr);
            if (address < base || address - base >= buffer_.size()) return;
            const auto offset = static_cast<std::uint32_t>(address - base);
            // M3 (threat model T5/P1): a block is freed only after its contents
            // are cleared, so free bytes past the link are zero: the image goes
            // as it is, and a delta carries a free block only when it comes or
            // goes. A large block's whole pages go back to the OS instead
            // (Linux, XBUFFER_RETIRE_DISCARD_BYTES): a long-lived buffer's
            // outgrown vector block would otherwise keep dirty pages resident.
            const std::size_t cleared = std::min<std::size_t>(bytes, buffer_.size() - offset);
            const bool hooked = alloc_hooked();
            if (hooked && tx_) [[unlikely]] tx_save_free(offset, cleared);
            if (!detail::discard_retired_pages(ptr, cleared)) std::memset(ptr, 0, cleared);
            // A block that ends past the payload is not a block of it.
            if ((bytes & 7u) != 0 || cleared != bytes) {
                if (touch_log_) [[unlikely]] inband_log(offset, static_cast<std::uint32_t>(cleared));
                return;
            }
            if (hooked) [[unlikely]] return inband_push_zeroed<true>(offset, bytes, bytes);
            inband_push_zeroed<false>(offset, bytes, bytes);
        }

        // M3 zeroing of a retired block: 8..64 bytes (most blocks) use two
        // overlapping fixed-size stores instead of a memset call.
        static XBUFFER_DETAIL_INLINE void zero_retired(void* p, std::size_t n) noexcept {
            auto* bytes = static_cast<unsigned char*>(p);
            if (n >= 8u && n <= 64u) {
                if (n <= 16u) { std::memset(bytes, 0, 8); std::memset(bytes + n - 8u, 0, 8); }
                else if (n <= 32u) { std::memset(bytes, 0, 16); std::memset(bytes + n - 16u, 0, 16); }
                else { std::memset(bytes, 0, 32); std::memset(bytes + n - 32u, 0, 32); }
                return;
            }
            std::memset(bytes, 0, n);
        }


        // A free block whose bytes may hold anything (alignment padding):
        // cleared, then recorded.
        void push_free_block(std::uint32_t offset, std::uint32_t bytes) noexcept {
            if (tx_) [[unlikely]] tx_save_free(offset, bytes);
            std::memset(buffer_.data() + offset, 0, bytes);
            inband_push_zeroed(offset, bytes, bytes);
        }

        [[noreturn]] XBUFFER_DETAIL_COLD static void throw_no_room(XErrc code) {
            if (code == XErrc::capacity_exceeded) detail::throw_capacity_exceeded();
            XBUFFER_THROW(XBadAlloc(code, detail::failure_advice(code)));
        }

        void* bump_block(std::uint32_t bytes, std::size_t alignment, bool allow_growth) {
            auto* sm = arena();
            if (allow_growth && split_due()) (void)open_window(bytes + alignment, arena()->used_end);
            const size_type current_end = used_end_clamped();
            // Align the address. The base is page aligned on VM, 64-byte on a
            // slot: for alignment <= 8 that is the offset, which cannot
            // overflow (current_end <= MAX_PAYLOAD).
            size_type start = align_up(current_end, 8u);
            if (alignment > 8u) [[unlikely]] {
                const auto base = reinterpret_cast<std::uintptr_t>(buffer_.data());
                const auto limit = (std::numeric_limits<std::uintptr_t>::max)();
                if (current_end > limit - base || alignment - 1u > limit - base - current_end)
                    XBUFFER_THROW(XBadAlloc());
                start = align_up(base + current_end, alignment) - base;
            }
            if (start > MAX_PAYLOAD || bytes > MAX_PAYLOAD - start) throw_no_room(past_reach(start + bytes - current_end));
            if (!extend_allocation(start + bytes, allow_growth)) [[unlikely]] {
                // A pin scope goes on in a window (open_window). Its payload
                // is aligned as the slot's.
                if (allow_growth && packed_.pinned) {
                    const XErrc room = open_window(start + bytes - current_end, sm->used_end);
                    if (room == XErrc::ok) return bump_block(bytes, alignment, allow_growth);
                    throw_no_room(room);
                }
                // Past the maximum: capacity_exceeded, as reserve_in_place answers;
                // otherwise the policy or the OS refused the storage.
                if (!buffer_.empty() && start + bytes > buffer_.maximum_capacity()) detail::throw_capacity_exceeded();
                throw_no_room(XErrc::out_of_storage);
            }
            // Publish the allocation before any host callback can observe it.
            sm->used_end = static_cast<std::uint32_t>(start + bytes);
            void* result = payload_byte_address(start);
            // Alignment padding (alignment > 8 only) stays an exact free block
            // (recorded in the payload: no host callback runs).
            if (start != current_end)
                push_free_block(static_cast<std::uint32_t>(current_end),
                                static_cast<std::uint32_t>(start - current_end));
            return result;
        }

        void publish_host_owner() noexcept { buffer_.set_host_owner(this); }


        // Host-only lease that host-callback revalidation reads. A record
        // follows one payload reservation, not a Core object's address, and is
        // never revived after release.
        struct OwnerRecord {
            const void* const payload;
            std::atomic<XBufferCore*> owner;
            OwnerRecord(const void* base, XBufferCore* value) noexcept : payload(base), owner(value) {}
        };
        using OwnerRecordPtr = std::shared_ptr<OwnerRecord>;

        static size_type align_up(size_type value, size_type alignment) noexcept {
            return (value + alignment - 1u) & ~(alignment - 1u);
        }

        // The record's owner field says whether its payload is still owned
        // (null once released or before a receive publishes it). The owner
        // itself is the payload's host word, republished by every ownership
        // change; swap() does not write records, so the field may name an
        // earlier owner.
        static XBufferCore* record_owner(const OwnerRecordPtr& record) noexcept {
            if (!record || !record->owner.load(std::memory_order_acquire)) return nullptr;
            return owned_record_owner(*record);
        }
        // The owner of a record whose owner field is set: its payload is
        // live, and the host word names the owner whose buffer starts there.
        static XBufferCore* owned_record_owner(const OwnerRecord& record) noexcept {
            return *reinterpret_cast<XBufferCore* const*>(
                static_cast<const char*>(record.payload) - sizeof(void*));
        }

        static XBufferCore& require_record_owner(const OwnerRecordPtr& record) {
            detail::owner_lookup_count(&detail::OwnerLookupStats::slow_revalidations);
            if (auto* owner = record_owner(record)) return *owner;
            XBUFFER_THROW(XException(XErrc::invalid_state, "arena owner lookup failed"));
        }

        static detail::vstatus require_record_owner_v(const OwnerRecordPtr& record, XBufferCore*& out) {
            detail::owner_lookup_count(&detail::OwnerLookupStats::slow_revalidations);
            if (auto* owner = record_owner(record)) {
                out = owner;
                return detail::vok();
            }
            XBUFFER_VFAIL(XException, XErrc::invalid_state, "arena owner lookup failed");
        }

        static size_type min_payload_size() noexcept {
            return sizeof(arena_header); // 40: a multiple of 8 on every platform
        }

        // Storage rule. VM: a pool, Pinned, Automatic with a maximum above
        // SLOT_MAX, or an initial size above it. Pinned slot of the maximum:
        // Automatic and Explicit with a maximum of at most SLOT_MAX. Movable
        // slot: otherwise, sized for the initial size.
        struct StoragePlan {
            std::size_t slot_class; // SlotGeometry::classes: VM
            bool movable;
        };
        static detail::vstatus plan_storage(size_type initial, size_type maximum, XGrowPolicy growth,
                                            bool pooled, XStorage request, StoragePlan& plan) {
            using Geometry = detail::SlotGeometry;
            constexpr StoragePlan vm{Geometry::classes, false};
            plan = vm;
            if (growth == XGrowPolicy::Relocating) {
                // Its storage is chosen by relocating_owner.
                if (pooled || request == XStorage::Pinned)
                    XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                        "XGrowPolicy::Relocating takes no pool and no XStorage::Pinned");
                return detail::vok();
            }
            if (request == XStorage::Pinned) return detail::vok();
            auto refuse = [&]() -> detail::vstatus {
                if (request == XStorage::Movable)
                    XBUFFER_VFAIL_STD(std::invalid_argument, XErrc::invalid_argument,
                        "XStorage::Movable needs slot storage: no pool, initial size <= SLOT_MAX, "
                        "and maximum <= SLOT_MAX with Automatic growth");
                return detail::vok();
            };
            if (!Geometry::enabled || pooled) return refuse();
            if (maximum <= Geometry::max_payload && growth != XGrowPolicy::InPlace) {
                plan = {Geometry::class_for(maximum), false};
                return detail::vok();
            }
            if (growth == XGrowPolicy::Automatic || initial > Geometry::max_payload) return refuse();
            plan = {Geometry::class_for(initial), true};
            return detail::vok();
        }

        // Storage work where std::bad_alloc or std::length_error mean no
        // memory: they become XBadAlloc (out_of_storage), with or without
        // exceptions.
        template <typename Step>
        static detail::vstatus as_arena_failure(Step&& step) {
#if XBUFFER_NO_EXCEPTIONS
            if (step()) return true;
            const auto code = detail::pending_error().code;
            if (code == XErrc::host_allocation_failed || code == XErrc::length_error)
                return detail::record_failure(XErrc::out_of_storage, "XBuffer arena allocation failed");
            return false;
#else
            try {
                step();
            } catch (const std::bad_alloc&) {
                throw XBadAlloc();
            } catch (const std::length_error&) {
                throw XBadAlloc();
            }
#endif
        }

        // as_arena_failure for std::bad_alloc only.
        template <typename Step>
        static detail::vstatus as_arena_alloc_failure(Step&& step) {
#if XBUFFER_NO_EXCEPTIONS
            if (step()) return true;
            if (detail::pending_error().code == XErrc::host_allocation_failed)
                return detail::record_failure(XErrc::out_of_storage, "XBuffer arena allocation failed");
            return false;
#else
            try {
                step();
            } catch (const std::bad_alloc&) {
                throw XBadAlloc();
            }
#endif
        }

        static bool plans_slot(const StoragePlan& plan) noexcept {
            return plan.slot_class != detail::SlotGeometry::classes;
        }

        detail::vstatus init_fresh(size_type size, size_type max_reserved, const XBufferPool& pool = {},
                                   XStorage request = XStorage::Auto, size_type reserve = 0) {
            return init_fresh_body(size, max_reserved, pool, request, reserve);
        }
        // init_fresh's body, inline in create_receiver_storage too (a caller
        // of init_fresh there would change how the other paths inline it).
        XBUFFER_DETAIL_INLINE detail::vstatus init_fresh_body(size_type size, size_type max_reserved,
                                                              const XBufferPool& pool, XStorage request,
                                                              size_type reserve) {
            if (size > MAX_PAYLOAD || max_reserved > MAX_PAYLOAD)
                XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::payload_limit_message);
            size = std::max(size, min_payload_size());
            if (size > max_reserved) XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::initial_size_message);
            StoragePlan plan;
            XBUFFER_VTRY(plan_storage(size, max_reserved, packed_.growth_policy, pool.enabled(), request, plan));
            XBUFFER_VTRY(as_arena_failure([&]() -> detail::vstatus {
                flags_.free_table_lost = false;
                detail::VirtualMemoryStorage temporary;
                // A fresh slot can initialize the destination directly. A
                // Prepare failure must release it just like a failed temporary.
                // VM creation still stages all steps before publication.
                auto& owner = plans_slot(plan) && !buffer_.data() ? buffer_ : temporary;
                if (packed_.growth_policy == XGrowPolicy::Relocating) {
                    if (!relocating_owner(owner, size, max_reserved, std::max(size, reserve_or_default(reserve, size))))
                        XBUFFER_VFAIL_BAD_ALLOC();
                    if (!owner.grow_to(size)) XBUFFER_VFAIL_BAD_ALLOC();
                } else if (plans_slot(plan)) {
                    XBUFFER_VTRY(detail::VirtualMemoryStorage::for_slot_v(owner, plan.slot_class, max_reserved,
                                                                          plan.movable));
                    if (!owner.grow_to(size)) {
                        owner = {};
                        XBUFFER_VFAIL_BAD_ALLOC();
                    }
                } else {
                    XBUFFER_VTRY(detail::VirtualMemoryStorage::create_v(owner, size, max_reserved, pool));
                }
                if (&owner != &buffer_) buffer_ = std::move(owner);
                if (request == XStorage::Pinned) buffer_.pin();
                forget_reset_dirt();
                return detail::vok();
            }));
            write_empty_header();
            publish_host_owner();
            return detail::vok();
        }

        detail::vstatus init_from_bytes(const char* data, size_type size, size_type max_reserved,
                                        const XBufferPool& pool = {}, XStorage request = XStorage::Auto,
                                        size_type reserve = 0) {
            StoragePlan plan;
            XBUFFER_VTRY(plan_storage(size, max_reserved, packed_.growth_policy, pool.enabled(), request, plan));
            return init_from_storage(data, size, max_reserved, request, [&](detail::VirtualMemoryStorage& owner) -> detail::vstatus {
                if (packed_.growth_policy == XGrowPolicy::Relocating) {
                    if (!relocating_owner(owner, size, max_reserved, std::max(size, reserve_or_default(reserve, size))))
                        XBUFFER_VFAIL_BAD_ALLOC();
                    return owner.assign_bytes_v(data, size);
                }
                if (!plans_slot(plan) || size > max_reserved)
                    return detail::VirtualMemoryStorage::from_bytes_v(owner, data, size, max_reserved, pool);
                XBUFFER_VTRY(detail::VirtualMemoryStorage::for_slot_v(owner, plan.slot_class, max_reserved,
                                                                      plan.movable));
                return owner.assign_bytes_v(data, size);
            });
        }

        // Wire payload: extents and sizes validated by the caller.
        detail::vstatus init_from_wire(const WirePayload& wire, size_type size, size_type max_reserved,
                                       const XBufferPool& pool = {}, XStorage request = XStorage::Auto,
                                       size_type reserve = 0) {
            StoragePlan plan;
            XBUFFER_VTRY(plan_storage(size, max_reserved, packed_.growth_policy, pool.enabled(), request, plan));
            return init_from_storage(wire.stored, size, max_reserved, request,
                                     [&](detail::VirtualMemoryStorage& owner) -> detail::vstatus {
                const char* extents = static_cast<const char*>(wire.extents) + wire.extent_count * 8u;
                if (packed_.growth_policy == XGrowPolicy::Relocating && size <= max_reserved) {
                    if (!relocating_owner(owner, size, max_reserved, std::max(size, reserve_or_default(reserve, size))))
                        XBUFFER_VFAIL_BAD_ALLOC();
                    if (wire.extent_count == 0)
                        XBUFFER_VTRY(owner.assign_bytes_v(wire.stored, size));
                    else
                        XBUFFER_VTRY(owner.assign_extents_v(extents, wire.extents, wire.extent_count, size));
                } else if (!plans_slot(plan) || size > max_reserved) {
                    if (wire.extent_count == 0)
                        XBUFFER_VTRY(detail::VirtualMemoryStorage::from_bytes_v(owner, wire.stored, size, max_reserved,
                                                                                pool));
                    else
                        XBUFFER_VTRY(detail::VirtualMemoryStorage::from_extents_v(owner, extents, wire.extents,
                                                                                  wire.extent_count, size,
                                                                                  max_reserved, pool));
                } else {
                    XBUFFER_VTRY(detail::VirtualMemoryStorage::for_slot_v(owner, plan.slot_class, max_reserved,
                                                                          plan.movable));
                    if (wire.extent_count == 0)
                        XBUFFER_VTRY(owner.assign_bytes_v(wire.stored, size));
                    else
                        XBUFFER_VTRY(owner.assign_extents_v(extents, wire.extents, wire.extent_count, size));
                }
                if (wire.extent_count != 0) copy_wire_header(owner.data(), wire.stored);
                // The image carries its free blocks: the caller's check takes
                // them (or rejects the load).
                flags_.free_table_lost = false;
                return detail::vok();
            });
        }

        // `make` fills an empty owner (returning detail::vstatus).
        template <typename Make>
        detail::vstatus init_from_storage(const char* data, size_type size, size_type max_reserved,
                                          XStorage request, Make&& make) {
            if (size > MAX_PAYLOAD || max_reserved > MAX_PAYLOAD)
                XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::payload_limit_message);
            if (!data || size < sizeof(arena_header)) {
                XBUFFER_VFAIL(XException, XErrc::invalid_payload_header, "XBufferCore: payload too small");
            }
            if (size > max_reserved) XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::arena_failure_message);
            XBUFFER_VTRY(as_arena_failure([&]() -> detail::vstatus {
                // Free blocks of an unverified payload are unknown until a verified
                // load checks its free directory (or a typed walk recomputes it).
                flags_.free_table_lost = true;
                detail::VirtualMemoryStorage owner;
                XBUFFER_VTRY(make(owner));
                buffer_ = std::move(owner);
                if (request == XStorage::Pinned) buffer_.pin();
                forget_reset_dirt();
                return detail::vok();
            }));
            flags_.typed_root_access_allowed = false;
            XBUFFER_VTRY(check_reinit_payload());
            publish_host_owner();
            return detail::vok();
        }

        // Out of line: inlining the short path into every move site changes
        // register allocation in unrelated callers (GCC 16 reloc map.find).
        XBUFFER_DETAIL_NOINLINE void move_from(XBufferCore&& other) noexcept {
            XBUFFER_DETAIL_THREAD_USE(*this, "a move of the buffer");
            XBUFFER_DETAIL_THREAD_USE(other, "a move of the buffer");
            XBUFFER_DETAIL_CHANGE(*this, "a move of the buffer");
            XBUFFER_DETAIL_CHANGE(other, "a move of the buffer");
            if (holds_nothing()) [[likely]] {
                // Nothing to retire (a new or moved-from target, as in all
                // three moves of std::swap): take other's storage, record,
                // free and schema state; other keeps this empty storage and
                // the default state. Each epoch still advances by one. (No
                // transaction runs here: one needs content. One on other
                // ends below, after its content and touch log came here: it
                // has a block, as its root's proxy made one.)
                buffer_.swap(other.buffer_);
                owner_record_.swap(other.owner_record_);
                // other gets the default flags and the hooks of the touch
                // log it gets: one word each way.
                const auto mine = std::bit_cast<std::uint32_t>(flags_);
                flags_ = other.flags_;
                other.flags_ = std::bit_cast<Flags>((mine & flags_hooks_bits) | flags_moved_from_bits);
                touch_log_.swap(other.touch_log_);
                publish_host_owner();
                if (ctl_ || other.ctl_ || packed_.pinned || other.packed_.pinned || handoff_ || other.handoff_)
                    [[unlikely]] {
                    if (tx_ || other.tx_) [[unlikely]] {
                        tx_abandon();
                        if (other.tx_) other.tx_end_moved(*this);
                    }
                    promote_bare_pin();
                    other.promote_bare_pin();
                    retire_ctl();
                    ctl_ = std::exchange(other.ctl_, nullptr);
                    quarantine_.swap(other.quarantine_);
                    packed_.quarantined = std::exchange(other.packed_.quarantined, std::uint8_t{0});
                    refused_need_ = other.refused_need_;
                    split_ = std::exchange(other.split_, nullptr);
                    adopt_ctl();
                    other.adopt_ctl();
                    // adopt_ctl set each pin flag: the rest moves by member.
                    packed_.growth_policy = std::exchange(other.packed_.growth_policy, XGrowPolicy::InPlace);
                    packed_.reset_dirty_end = std::exchange(other.packed_.reset_dirty_end, 0u);
                } else {
                    // Neither side is pinned or has a block or handoff:
                    // policy and reset mark move as one word.
                    const auto theirs = other.packed_bits();
                    other.set_packed_bits(0);
                    set_packed_bits(theirs);
                }
                root_key_ = std::exchange(other.root_key_, nullptr);
                advance_epoch();
                other.advance_epoch();
                if (other.spare_list_) [[unlikely]] take_spare_list(other);
                update_registry_owner();
                return;
            }
            if (tx_ || other.tx_) [[unlikely]] {
                tx_abandon();
                other.tx_abandon();
            }
            const auto target_epoch = m_epoch;
            const auto source_epoch = other.m_epoch;
            XBufferCore retired;
            // Both swaps exchange every storage, schema and free-list member
            // and publish matching record owners without releasing a host
            // object, so no old pool or vector calls operator delete
            // mid-transfer.
            retired.swap(*this);
            swap(other);
            // Preserve the existing one-invalidation-per-Core epoch contract.
            const auto watch_epoch = m_epoch;  // swap(other) tagged the incoming spare list with it
            m_epoch = target_epoch + 1u;
            other.m_epoch = source_epoch + 1u;
            if (spare_list_) [[unlikely]] retag_spare_list(watch_epoch);
            // Only now destroy retired target resources. Any delete reentry
            // sees the fully published incoming payload, schema and free cache.
        }

        // No storage, slot, pool or registry record: retiring this owner
        // would release nothing.
        bool holds_nothing() const noexcept {
            return !buffer_.data() && !buffer_.is_slot() && !buffer_.pool().enabled() && !owner_record_;
        }

        void update_registry_owner() noexcept {
            if (!owner_record_) return;
            owner_record_->owner.store(this, std::memory_order_release);
            detail::owner_lookup_count(&detail::OwnerLookupStats::owner_updates);
        }

        void unregister_registry() noexcept {
            auto record = std::move(owner_record_);
            if (!record) return;
            record->owner.store(nullptr, std::memory_order_release);
            // A cache may retain the inert record, never its released mapping.
        }

    public:
        // This owner's record (OwnerRecord), made on first use: what the
        // paths that run a host callback (host allocation, predicate)
        // re-resolve after it: stable_erase_if, save_general_v,
        // save_compact_into. Its one allocation (new_handler reentry
        // included) precedes its publication. Throws XBadAlloc.
        OwnerRecordPtr owner_identity() {
            if (!owner_record_) [[unlikely]] {
                if (std::exchange(detail::pending_registry_failure, false)) XBUFFER_THROW(XBadAlloc());
                OwnerRecordPtr record;
                XBUFFER_TRY {
                    // From malloc: no new_handler runs, so nothing can move or
                    // release this owner while its record is made.
                    record = std::allocate_shared<OwnerRecord>(detail::MallocAllocator<OwnerRecord>{},
                                                               buffer_.data(), this);
                } XBUFFER_CATCH(const std::bad_alloc&) {
                    XBUFFER_THROW(XBadAlloc());
                }
                owner_record_ = std::move(record);
                detail::owner_lookup_count(&detail::OwnerLookupStats::registrations);
                detail::owner_lookup_count(&detail::OwnerLookupStats::record_object_bytes, sizeof(OwnerRecord));
            }
            return owner_record_;
        }

    private:

        // Moves this owner to the storage a buffer of its maximum and policy, created with
        // `logical` bytes, gets (plan_storage; no pool). With `copy` the used bytes come
        // along (the rest reads zero); without it the caller overwrites the content
        // (reload). Same lineage at a new address. All is prepared first; on failure
        // nothing changed (false).
        XBUFFER_DETAIL_NOINLINE bool replace_storage(size_type logical, bool copy) noexcept {
            const auto maximum = buffer_.maximum_capacity();
            if (logical > maximum) return false;
            // A pin scope holds plain references into the payload.
            if (packed_.pinned) return false;
            detail::VirtualMemoryStorage next;
            XBUFFER_TRY {
                StoragePlan plan;
                XBUFFER_VTRY_OR(false, plan_storage(logical, maximum, packed_.growth_policy, false,
                                                    buffer_.pinned() ? XStorage::Pinned : XStorage::Auto, plan));
                if (packed_.growth_policy == XGrowPolicy::Relocating) {
                    if (!relocating_owner(next, logical, maximum, relocation_target(logical))) return false;
                    if (copy) XBUFFER_VTRY_OR(false, next.assign_bytes_v(buffer_.data(), used_end_clamped()));
                } else if (plans_slot(plan)) {
                    XBUFFER_VTRY_OR(false, detail::VirtualMemoryStorage::for_slot_v(next, plan.slot_class, maximum,
                                                                                    plan.movable));
                    if (copy) XBUFFER_VTRY_OR(false, next.assign_bytes_v(buffer_.data(), used_end_clamped()));
                } else if (copy) {
                    XBUFFER_VTRY_OR(false, detail::VirtualMemoryStorage::from_bytes_v(
                        next, buffer_.data(), used_end_clamped(), maximum, {}));
                } else {
                    XBUFFER_VTRY_OR(false, detail::VirtualMemoryStorage::create_v(next, 0, maximum));
                }
                if (copy && !next.grow_to(logical)) return false;
            } XBUFFER_CATCH(...) {
                return false;
            }
            // The record names the old storage: it reads as released, and a
            // new one is made on its next use (owner_identity).
            unregister_registry();
            if (buffer_.pinned()) next.pin();
            buffer_.swap(next);
            forget_reset_dirt();  // the new storage holds the used bytes and zeros
            publish_host_owner();
            advance_epoch();
            move_ctl();
#if defined(XBUFFER_STRESS_RELOCATE)
            // Stress mode: a Relocating buffer's old storage becomes
            // inaccessible instead.
            if (packed_.growth_policy == XGrowPolicy::Relocating) detail::StressGraveyard::bury(std::move(next));
#endif
            return true;
            // `next` (the old storage) is released here.
        }

        // An owner without storage gets one for a reload of `size` bytes, as
        // load_verified would without a maximum (DEFAULT_MAXIMUM_CAPACITY,
        // this owner's growth policy).
        detail::vstatus ensure_storage(size_type size) {
            if (!buffer_.data()) return create_storage(size);
            return detail::vok();
        }

    protected:
        // XReceiver::reload or a key delta into a buffer without storage:
        // storage with the receiver's MaximumCapacity, as its load gives, for
        // `size` bytes (the path after it grows as needed); above the limit,
        // capacity_exceeded and still none. On any later failure the caller
        // restores the buffer (drop_receiver_storage).
        XBUFFER_DETAIL_COLD detail::vstatus create_receiver_storage(size_type size, const MaximumCapacity& cap) {
            if (size > cap.value) XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::arena_failure_message);
            packed_.growth_policy = cap.growth;
            XBUFFER_VTRY(init_fresh_body(std::max(size, min_payload_size()), cap.value, cap.pool, cap.storage, cap.reserve));
            move_ctl();  // a proxy made while there was no storage made the block
            return detail::vok();
        }
        // The same buffer after the reload or delta failed: without storage
        // again, with the growth policy it had before (`own`).
        XBUFFER_DETAIL_COLD void drop_receiver_storage(XGrowPolicy own) noexcept {
            *this = XBufferCore();
            packed_.growth_policy = own;
        }

    private:
        // Cold half of ensure_storage, out of line so the inlined reinit
        // admission stays small.
        XBUFFER_DETAIL_NOINLINE detail::vstatus create_storage(size_type size) {
            if (size > DEFAULT_MAXIMUM_CAPACITY)
                XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::arena_failure_message);
            const auto initial = std::max(size, min_payload_size());
            XBUFFER_VTRY(init_fresh(initial, DEFAULT_MAXIMUM_CAPACITY));
            move_ctl();  // as create_receiver_storage
            return detail::vok();
        }

        size_type used_end_clamped() const noexcept {
            const auto* sm = arena();
            if (!sm) return 0;
            size_type used = static_cast<size_type>(sm->used_end);
            if (used < min_payload_size()) used = min_payload_size();
            if (used > buffer_.size()) used = buffer_.size();
            return used;
        }

        char* payload_byte_address(size_type offset) noexcept { return buffer_.data() + offset; }
        const char* payload_byte_address(size_type offset) const noexcept { return buffer_.data() + offset; }

        template <typename T>
        T* object_at_offset(std::uint64_t offset) noexcept {
            if (offset == 0 || offset > buffer_.size() ||
                sizeof(T) > buffer_.size() - offset) {
                return nullptr;
            }
            auto* raw = payload_byte_address(static_cast<size_type>(offset));
            if (reinterpret_cast<std::uintptr_t>(raw) % alignof(T) != 0) return nullptr;
            return std::launder(reinterpret_cast<T*>(raw));
        }

        template <typename T>
        const T* object_at_offset_const(std::uint64_t offset) const noexcept {
            if (offset == 0 || offset > buffer_.size() ||
                sizeof(T) > buffer_.size() - offset) {
                return nullptr;
            }
            auto* raw = payload_byte_address(static_cast<size_type>(offset));
            if (reinterpret_cast<std::uintptr_t>(raw) % alignof(T) != 0) return nullptr;
            return std::launder(reinterpret_cast<const T*>(raw));
        }

        // Inlined into make<T>(): the root is the first block of an empty
        // image, so it bumps to root_at.
        template <typename T, typename... Args>
        XBUFFER_DETAIL_INLINE T* construct_root_object(Args&&... args) {
            static_assert(alignof(T) <= 8, "the root object is at offset 40: its alignment is at most 8");
            if constexpr (sizeof(T) > MAX_PAYLOAD) detail::throw_capacity_exceeded();
            if (arena()->used_end != root_at) {
                XBUFFER_THROW(XException(XErrc::invalid_state, "XBufferCore: object slot already populated"));
            }
            const auto block = arena_header::block_size(static_cast<std::uint32_t>(sizeof(T)));
            void* raw = allocate_block(block, alignof(T));
            (void)block;
            T* obj;
            XBUFFER_TRY {
                obj = std::construct_at(reinterpret_cast<T*>(raw), std::forward<Args>(args)...);
            } XBUFFER_CATCH(...) {
                // The image is empty again (what the constructor allocated
                // goes with it), so the next root lands at root_at too.
                clear_used_payload();
                XBUFFER_RETHROW;
            }
            return obj;
        }

        static constexpr std::size_t regrow_step = 4096;
        static constexpr std::uint32_t first_dirty_step = 256;

        XBUFFER_DETAIL_INLINE bool extend_allocation(size_type required, bool allow_growth) {
            if (required <= buffer_.size()) return true;
            if (!allow_growth || packed_.growth_policy == XGrowPolicy::Explicit || buffer_.empty()) return false;
            // In place, up to the edge of the storage or of a split
            // buffer's window only.
            const auto maximum = buffer_.reservation_limit();
            if (required > maximum) return extend_window(required);
            note_growth();
            // Throw on an OS/preparation failure. In particular, a container's
            // failed tail expansion must not silently retry via a new allocation.
            if (!buffer_.grow_to(extent_target(required, maximum))) XBUFFER_THROW(XBadAlloc());
            return true;
        }
        // The same for a container that grows in place: a call. (Inlined there
        // too, GCC 16 no longer inlines insert() into its callers.)
        bool ensure_allocation_extent(size_type required) { return extend_allocation(required, true); }

        // A reload can leave a large dirty tail. Start clearing it in
        // small steps, resetting the budget lazily on an epoch change.
        size_type next_dirty_step() noexcept {
            if (dirty_epoch_ != m_epoch) [[unlikely]] {
                dirty_epoch_ = m_epoch;
                dirty_step_ = first_dirty_step;
            }
            const auto step = dirty_step_;
            if (dirty_step_ < regrow_step) dirty_step_ *= 2;
            return step;
        }

        // The logical length extend_allocation grows to for
        // `required` bytes, at most `maximum`.
        size_type extent_target(size_type required, size_type maximum) noexcept {
            const auto current = buffer_.size();
            const auto geometric = current > maximum / 2 ? maximum : current * 2;
            auto target = std::max<std::size_t>(required, geometric);
            // Below zero_from() (bytes exposed before an in-place reload
            // shrank the logical length) grow_to must memset every exposed
            // byte, so doubling would clear far more than the tail uses: grow
            // in steps there, from 256 B per epoch doubling to 4 KiB (an owner
            // that grows once clears a few cache lines, not a cold page; one
            // that keeps growing reaches 4 KiB after five calls). Past it
            // fresh pages are zero and growth is geometric. Keyed on the epoch
            // so the reload path does not pay. The wire does not depend on the
            // logical length.
            if (required < buffer_.zero_from()) {
                target = (std::max)(required, (std::min)(geometric, current + next_dirty_step()));
            }
            return target;
        }

        // Relocating storage: an empty owner holding `needed` bytes, aiming
        // at `want`: a slot when a class holds `want` (else any class down to
        // `needed`), otherwise a VM reservation of `want` halved toward
        // `needed` while the OS refuses. False (nothing taken) when nothing
        // holds `needed`.
        static bool relocating_owner(detail::VirtualMemoryStorage& owner, size_type needed, size_type maximum,
                                     size_type want) noexcept {
            using Geometry = detail::SlotGeometry;
            if (needed > maximum) return false;
            want = std::min(std::max(want, needed), maximum);
            if (needed <= Geometry::slab_max_payload && want <= Geometry::slab_max_payload) {
                // The smallest class holding `bytes`: a slot of 2^(10 + cls).
                constexpr auto class_of = [](size_type bytes) noexcept -> std::size_t {
                    const auto width = static_cast<std::size_t>(std::bit_width(bytes + Geometry::header_bytes - 1));
                    return width > Geometry::min_shift ? width - Geometry::min_shift : 0;
                };
                const auto low = class_of(needed);
                for (auto cls = class_of(want) + 1; cls-- > low;)
                    if (owner.take_slot(cls, maximum, true)) return true;
            }
            for (size_type reserve = want;;) {
                detail::VirtualMemoryStorage next;
                bool reserved = false;
                XBUFFER_TRY {
                    reserved = [&]() -> bool {
                        XBUFFER_VTRY_OR(false, detail::VirtualMemoryStorage::create_v(next, 0, reserve));
                        return true;
                    }();
                } XBUFFER_CATCH(...) {
                    reserved = false;
                }
                if (reserved) {
#if XBUFFER_NO_EXCEPTIONS
                    (void)detail::take_pending_error(); // an earlier, larger attempt's failure
#endif
                    next.raise_maximum(maximum);
                    owner.swap(next);
                    return true;
                }
                if (reserve <= needed) return false;
                reserve = std::max(needed, reserve / 2);
            }
        }

        // Where a full relocating buffer moves for `needed` bytes: larger
        // slots while the classes below RELOCATING_RESERVE grow (a buffer
        // started small by with_reserve), else the maximum (RELOCATE_STEP
        // 0, servers) or RELOCATE_STEP, then doubling.
        size_type relocation_target(size_type needed) const noexcept {
            const size_type maximum = buffer_.maximum_capacity();
            const size_type current = buffer_.reservation_limit();
            if (buffer_.is_slot() && current < RELOCATING_RESERVE) {
                size_type next = current > MAX_PAYLOAD / 2 ? MAX_PAYLOAD : current * 2 + 64;
                if (next < needed) next = needed;
                if (next <= RELOCATING_RESERVE) return next;
            }
            if constexpr (RELOCATE_STEP == 0) {
                return maximum;
            } else {
                size_type next = std::max<size_type>(RELOCATE_STEP, current > MAX_PAYLOAD / 2 ? MAX_PAYLOAD : current * 2);
                while (next < needed && next <= MAX_PAYLOAD / 2) next *= 2;
                return std::min(std::max(next, needed), maximum);
            }
        }

        // MaximumCapacity::reserve as payload bytes, for a buffer that starts
        // with `bytes` of content.
        static size_type reserve_or_default(size_type reserve, size_type bytes) noexcept {
            if (reserve == 0) return relocating_first_reserve(bytes);
            return reserve > detail::SlotGeometry::header_bytes ? reserve - detail::SlotGeometry::header_bytes : 1;
        }

    protected:
        // Non-throwing storage init helpers for try_create / try_clone / try_load.
        detail::vstatus init_fresh_v(size_type size, MaximumCapacity cap) {
            packed_.growth_policy = cap.growth;
            return init_fresh(size, cap.value, cap.pool, cap.storage, cap.reserve);
        }

        detail::vstatus init_fresh_default_v(size_type size) {
            if (size > MAX_PAYLOAD)
                XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::payload_limit_message);
            return init_fresh(size, std::max(size, DEFAULT_MAXIMUM_CAPACITY));
        }

        detail::vstatus init_bytes_v(const char* data, size_type size, MaximumCapacity cap) {
            packed_.growth_policy = cap.growth;
            return init_from_bytes(data, size, cap.value, cap.pool, cap.storage, cap.reserve);
        }

        // The WirePayload constructor's body, for a default-constructed
        // buffer: the non-throwing load entries report failure instead.
        detail::vstatus init_wire_v(const WirePayload& wire, size_type size, MaximumCapacity cap) {
            packed_.growth_policy = cap.growth;
            return init_from_wire(wire, size, cap.value, cap.pool, cap.storage, cap.reserve);
        }

        // Fast fresh load of an admitted dense image into slot storage on a
        // default-constructed buffer (load_admit_v fast path).
        XBUFFER_DETAIL_INLINE bool init_slot_image_direct(std::size_t cls, size_type max_reserved,
                                                          const char* image, size_type size) noexcept {
            return buffer_.take_slot_copy(cls, max_reserved, image, size, this);
        }

        // An open pin scope keeps its storage, and a split buffer's content is
        // replaced in its slot (drop_split). A reload, key delta, clone_into or
        // reset whose `size` bytes only other storage can hold is refused with
        // borrowed before anything changes.
        XBUFFER_DETAIL_INLINE bool scope_refuses(size_type size) const noexcept {
            return packed_.pinned && size > buffer_.reservation_limit() && size <= maximum_capacity();
        }
        static constexpr const char* scope_refused_message =
            "the new content does not fit the storage of the open pin scope (edit, read, build); "
            "replace the content after the scope";

        // In-place reload/reset: mapping, address and registration stay; typed
        // pointers into the old content are invalidated (epoch) and typed root
        // access is off until the caller finishes verification.
        XBUFFER_DETAIL_INLINE void begin_reinit() noexcept {
            XBUFFER_DETAIL_CHANGE(*this, "replacing the content");
            if (scope_marks() != 0) [[unlikely]] end_lineage();
            advance_epoch();
            flags_.free_table_lost = false;
            flags_.typed_root_access_allowed = false;
            root_key_ = nullptr;
        }

        // reset<T>() of an owner whose root key is T's: the image becomes its
        // header and T's root block at root_at, which the caller constructs
        // empty. The old content held that root, so used_end covers the block;
        // root key, typed access and fingerprint stay. Dirt past the block is
        // remembered as clear_used_payload does. On a failed construction the
        // caller calls forget_root().
        template <bool MayHaveBlock = true>
        XBUFFER_DETAIL_INLINE char* reset_keeping_root(std::uint32_t root_block) noexcept {
            if constexpr (MayHaveBlock) {
                if (scope_marks() != 0) [[unlikely]] end_lineage();
            }
            advance_epoch();
            flags_.free_table_lost = false;
            char* const base = buffer_.data();
            arena_header* const sm = arena_unchecked();
            const std::uint32_t used = sm->used_end;
            if constexpr (detail::scrub_reset) {
                std::memset(base + root_at, 0, used - root_at);
            } else {
                if (used > packed_.reset_dirty_end) packed_.reset_dirty_end = used;
#if defined(XBUFFER_STRESS_RELOCATE)
                std::memset(base + root_at, detail::stress_poison_byte, used - root_at);
#endif
            }
            // The magic word stays: the old content is an image.
            sm->used_end = static_cast<std::uint32_t>(root_at) + root_block;
            sm->extent_count = 0;
            sm->free_dir = 0;
            sm->free_bytes = 0;
            return base + root_at;
        }
        // reset_keeping_root's root did not construct: the image is empty
        // and has no root.
        void forget_root() noexcept {
            root_key_ = nullptr;
            flags_.typed_root_access_allowed = false;
            clear_used_payload();
        }

        // init_from_storage's admission against this owner's maximum; both
        // halves forced inline so reload_verified compiles as one function.
        template <typename Assign>
        detail::vstatus reinit_from_storage(const char* data, size_type size, Assign&& assign) {
            if (shrinks_by_page(size)) [[unlikely]] return reinit_from_storage_shrinking(data, size, assign);
            XBUFFER_VTRY(admit_reinit(size, data != nullptr));
            XBUFFER_VTRY(as_arena_failure(assign));
            return check_reinit_payload();
        }
        template <typename Assign>
        XBUFFER_DETAIL_NOINLINE detail::vstatus reinit_from_storage_shrinking(const char* data, size_type size,
                                                                             Assign& assign) {
            const ZeroTail tail = settled_zero_tail();
            XBUFFER_VTRY(admit_reinit(size, data != nullptr));
            XBUFFER_VTRY(as_arena_failure(assign));
            note_reinit_zero_tail(tail, size);
            return check_reinit_payload();
        }

        // In-place loads and the zero watermark: on a settled owner (exact free state, nothing
        // dirty past the logical length) [tail_clean_from(), logical) is zero, so after an
        // in-place load of `size` bytes only [size, that offset) can be dirty. Otherwise the
        // watermark stays at the old length and later growth clears zero bytes again.
        struct ZeroTail {
            const char* base = nullptr;
            size_type used_end = 0;
        };
        // Only a load that shrinks by at least a page lowers the watermark
        // enough to matter; reloads of similar size leave after one compare.
        static constexpr std::size_t zero_tail_min_gain = 4096;
        // One compare for a reload of similar size; a shrinking load takes an
        // out-of-line copy of the reinit, so none of it is if-converted into
        // every reload.
        XBUFFER_DETAIL_INLINE bool shrinks_by_page(size_type size) const noexcept {
            return std::size_t(size) + zero_tail_min_gain <= buffer_.size();
        }
        ZeroTail settled_zero_tail() const noexcept {
            const auto logical = buffer_.size();
            if (buffer_.zero_from() != logical || flags_.free_table_lost || logical < min_payload_size()) return {};
            const auto used = tail_clean_from();
            return {buffer_.data(), used < logical ? used : logical};
        }
        void note_reinit_zero_tail(const ZeroTail& tail, size_type size) noexcept {
            // A load ends at its logical length: a reset's dirt is
            // overwritten or lies past it (zero_from clears it on growth).
            // Forgotten only on the two out-of-line shrinking loads: a stale
            // mark costs at most one missed lowering.
            forget_reset_dirt();
            if (tail.base && tail.base == buffer_.data())
                buffer_.note_zero_from(std::max<std::size_t>(size, tail.used_end));
        }

        XBUFFER_DETAIL_INLINE detail::vstatus admit_reinit(size_type size, bool has_source = true) {
            if (has_source && size >= sizeof(arena_header) && size <= MAX_PAYLOAD) XBUFFER_VTRY(ensure_storage(size));
            if (buffer_.empty() && buffer_.maximum_capacity() == 0)
                XBUFFER_VFAIL(XException, XErrc::invalid_state, "XBufferCore: buffer has no storage");
            begin_reinit();
            if (size > MAX_PAYLOAD) XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::arena_failure_message);
            if (!has_source || size < sizeof(arena_header)) {
                XBUFFER_VFAIL(XException, XErrc::invalid_payload_header, "XBufferCore: payload too small");
            }
            if (size > buffer_.maximum_capacity())
                XBUFFER_VFAIL(XBadAlloc, XErrc::capacity_exceeded, detail::arena_failure_message);
            // A movable slot too small for the new content moves first; the
            // old content is discarded anyway, so nothing is copied.
            if ((buffer_.is_slot() ? size > buffer_.accessible_bytes()
                                   : packed_.growth_policy == XGrowPolicy::Relocating && size > buffer_.reservation_limit()) &&
                !replace_storage(size, false))
                XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
            // Free blocks are unknown until verification checks the free directory.
            flags_.free_table_lost = true;
            return detail::vok();
        }

        XBUFFER_DETAIL_INLINE detail::vstatus check_reinit_payload() {
            auto* sm = arena();
            if (sm->magic != image_magic) {
                XBUFFER_VFAIL(XException, XErrc::invalid_payload_header, "XBufferCore: payload header mismatch");
            }
            if (sm->used_end < min_payload_size() || sm->used_end > buffer_.size()) {
                XBUFFER_VFAIL(XException, XErrc::invalid_payload_header, "XBufferCore: payload used_end out of range");
            }
            // Every image's used_end is 8-aligned (blocks are multiples of 8),
            // so a bump needs no alignment test (try_bump_first).
            if ((sm->used_end & 7u) != 0) {
                XBUFFER_VFAIL(XException, XErrc::invalid_payload_header, "XBufferCore: payload used_end not 8-aligned");
            }
            // The free blocks of loaded bytes are unknown until a verified
            // load (or a clone's source) supplies them: no directory.
            if (flags_.free_table_lost) { sm->free_dir = 0; sm->free_bytes = 0; }
            zero_past_used_end();
            return detail::vok();
        }

        detail::vstatus reinit_from_bytes(const char* data, size_type size) {
            return reinit_from_storage(data, size, [&] { return buffer_.assign_bytes_v(data, size); });
        }

        // An image written into the storage in place (a delta key) carries
        // its free blocks: the caller's check takes them.
        void take_loaded_free_state() noexcept { flags_.free_table_lost = false; }

        // The header of a sparse wire (its extent count names the form; an
        // image is dense).
        static void copy_wire_header(char* base, const char* header) noexcept {
            std::memcpy(base, header, sizeof(arena_header));
            std::launder(reinterpret_cast<arena_header*>(base))->extent_count = 0;
        }

        detail::vstatus reinit_from_wire(const WirePayload& wire, size_type size) {
            return reinit_from_storage(wire.stored, size, [&]() -> detail::vstatus {
                if (wire.extent_count == 0) {
                    XBUFFER_VTRY(buffer_.assign_bytes_v(wire.stored, size));
                } else {
                    XBUFFER_VTRY(buffer_.assign_extents_v(static_cast<const char*>(wire.extents) + wire.extent_count * 8u,
                                                          wire.extents, wire.extent_count, size));
                    copy_wire_header(buffer_.data(), wire.stored);
                }
                // The image carries its free blocks: the caller's check takes
                // them (or rejects the load).
                flags_.free_table_lost = false;
                return detail::vok();
            });
        }

        // An in-place reload of a dense image of `size` bytes (used_end ==
        // size, checked by the caller), each message of a stream: the
        // accessible prefix holds it and it shrinks the length by less than a
        // page. Else reinit_from_wire.
        XBUFFER_DETAIL_INLINE bool can_reload_image_in_place(size_type size) const noexcept {
            // size >= sizeof(arena_header) (the caller's header check).
            return buffer_.holds_in_place(size) && !shrinks_by_page(size);
        }
        // Its copy: every admission check of admit_reinit holds, and
        // check_reinit_payload() by construction, so only the epoch and the
        // image change; the free state is the image's. Typed access and the
        // root key stay: the caller publishes the new root (at root_at, where
        // one of the type was) or resets the arena on failure. False: an
        // injected storage failure, nothing copied.
        XBUFFER_DETAIL_INLINE bool reload_image_in_place(const char* image, size_type size) noexcept {
            if (scope_marks() != 0) [[unlikely]] end_lineage();
            ++m_epoch;
            flags_.free_table_lost = false;
            return buffer_.assign_in_place(image, size);
        }

        // relayout<T>(): `image` (the dense image save_compact writes, smaller
        // than used_end) replaces the image in place. The lineage stays as after a
        // move: proxies re-resolve, root key, typed access and root stay. The
        // epoch advances (plain references invalid, the touch log restarts, the
        // spare watch is dropped). No free block. Dirt in [size, old used_end) is
        // remembered as a reset does; the relayout mark becomes `size`. False: an
        // injected storage failure, nothing changed. Outside pin scopes only.
        // At the end of the scope that split the buffer, from its parts: into the
        // slot, which holds `size` bytes, and the windows go back.
        XBUFFER_DETAIL_NOINLINE bool relayout_in_place(const char* image, size_type size) noexcept {
            auto old_used = used_end_clamped();
            if (Split* const split = split_state()) {
                const auto used = split->map(static_cast<std::uint32_t>(old_used));
                buffer_.set_extent(split->home);
                if ((size > buffer_.size() && !buffer_.grow_to(size)) || !buffer_.overwrite_in_place(image, size)) {
                    show_window(*split);
                    return false;
                }
                old_used = split->written[0];
                follow_split(nullptr);
                end_split(split, used);
            } else if (!buffer_.overwrite_in_place(image, size)) {
                return false;
            }
            if (ctl_) {
                ctl_->version += 2;
                ctl_->settle();
            }
            advance_epoch();
            flags_.free_table_lost = false;
            drop_spare_watch();
            if (old_used > size) {
                if constexpr (detail::scrub_reset) {
                    std::memset(buffer_.data() + size, 0, old_used - size);
                } else {
                    if (old_used > packed_.reset_dirty_end) packed_.reset_dirty_end = static_cast<std::uint32_t>(old_used);
#if defined(XBUFFER_STRESS_RELOCATE)
                    std::memset(buffer_.data() + size, detail::stress_poison_byte, old_used - size);
#endif
                }
            }
            set_relayout_mark(size);
            refit_smaller(size);
            return true;
        }

        // A buffer whose content `used` fills less than a quarter of its
        // movable slot moves to the slot that fits it (used only shrinks in a
        // relayout). Nothing changes when no smaller slot is free, nor while
        // a transaction is open (its rollback writes the image from before
        // the relayout into this storage; the commit refits).
        XBUFFER_DETAIL_NOINLINE void refit_smaller(size_type used) noexcept {
            if (!buffer_.movable() || tx_ || used >= buffer_.accessible_bytes() / 4) return;
            if (detail::SlotGeometry::class_for(used) < buffer_.slot_class()) (void)replace_storage(used, true);
        }

        // An image written in place (a delta key, apply_key): reinit's admission, then [0, size) exposed uncleared.
        // `clean_from`: the offset from which bytes are still zero.
        detail::vstatus reinit_for_overwrite(size_type size, std::size_t& clean_from) {
            XBUFFER_VTRY(admit_reinit(size));
            return as_arena_alloc_failure([&] { return buffer_.expose_for_overwrite_v(size, clean_from); });
        }

        // A receive its caller writes in place (XReceiver::prepare / commit).
        // open_overwrite drops the content and exposes `size` bytes; until
        // close_overwrite the logical length is 0, so every entry finds a
        // buffer without an arena and nothing reads the bytes. reset_dirty_end
        // holds the prepared size meanwhile (nothing else reads it at length
        // 0); zero_from covers the bytes, so growth clears them. Any entry that
        // gives the buffer a length again (a reset, a load) ends the receive.
        //
        // In place, when the storage holds the size and no pin scope is open:
        // writes this object's own fields only. The payload is not read, not
        // even its header (it is cold, and the receive overwrites it); so
        // the zero watermark is not lowered as a shrinking reload does.
        // False: an injected storage failure, nothing changed.
        XBUFFER_DETAIL_INLINE bool can_open_overwrite_in_place(size_type size) const noexcept {
            return !packed_.pinned && size != 0 && buffer_.holds_in_place(size);
        }
        XBUFFER_DETAIL_INLINE bool open_overwrite_in_place(size_type size) noexcept {
            if (!buffer_.open_in_place(size)) [[unlikely]] return false;
            begin_reinit();
            packed_.reset_dirty_end = static_cast<std::uint32_t>(size);
            return true;
        }
        // Any size, with reload's admission: the storage grows, or a movable
        // slot moves (nothing is copied). At least the 40 bytes a failed
        // receive leaves.
        detail::vstatus open_overwrite(size_type size) {
            size_type clean_from = 0;
            XBUFFER_VTRY(reinit_for_overwrite(std::max(size, min_payload_size()), clean_from));
            buffer_.set_length(0);
            flags_.free_table_lost = false;
            packed_.reset_dirty_end = static_cast<std::uint32_t>(size);
            return detail::vok();
        }
        // Whether `size` received bytes lie within an open receive. The
        // storage may have shrunk since (reclaim_tail_pages).
        XBUFFER_DETAIL_INLINE bool overwrite_open(size_type size) const noexcept {
            return buffer_.empty() && buffer_.data() != nullptr && size <= packed_.reset_dirty_end &&
                   size <= buffer_.accessible_bytes();
        }
        // The received bytes [0, size), a dense image of `size` bytes, become
        // the content; the caller publishes the root or resets the arena.
        // What was used in between (a proxy that recorded no_root) ends.
        XBUFFER_DETAIL_INLINE void close_overwrite(size_type size) noexcept {
            if (scope_marks() != 0) [[unlikely]] end_lineage();
            advance_epoch();
            flags_.free_table_lost = false;
            packed_.reset_dirty_end = 0;
            buffer_.set_length(size);
        }

        // clone()/clone_into(): the host state that travels with a payload
        // copied from a live buffer. The logical size grows to src's (at
        // most this maximum; the tail reads zero); the free state, typed
        // root access and root/schema binding are copied, since the bytes
        // are src's. Throws XBadAlloc, leaving the state the copy left.
        void copy_clone_state(const XBufferCore& src) {
            XBUFFER_VREQUIRE(copy_clone_state_v(src));
        }
        detail::vstatus copy_clone_state_v(const XBufferCore& src) {
            const auto logical = std::min(src.buffer_.size(), packed_.pinned ? buffer_.reservation_limit()
                                                                             : buffer_.maximum_capacity());
            if (logical > buffer_.size() && !buffer_.grow_to(logical) &&
                !((buffer_.movable() || packed_.growth_policy == XGrowPolicy::Relocating) && replace_storage(logical, true)))
                XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
            // The payload copy holds src's free blocks; its header words
            // (cleared by the load) are src's again.
            if (!src.flags_.free_table_lost) {
                arena()->free_dir = src.arena()->free_dir;
                arena()->free_bytes = src.arena()->free_bytes;
                inband_log_lost();
                flags_.free_table_lost = false;
            }
            flags_.typed_root_access_allowed = src.flags_.typed_root_access_allowed;
            root_key_ = src.root_key_;
            if (src.spare_watched()) [[unlikely]] copy_spare_watch(src);
            return detail::vok();
        }

        // clone_into(): src's used payload replaces this content in place,
        // like reload_verified (epoch advances). On failure this owner is an
        // empty arena.
        XBUFFER_DETAIL_INLINE void clone_state_from(const XBufferCore& src) {
            XBUFFER_DETAIL_CHANGE(*this, "clone_into() as its destination");
            if (clone_in_place(src)) [[likely]] return;
            clone_state_general(src);
        }

        // Non-throwing counterpart of clone_state_from for try_clone_into().
        detail::vstatus clone_state_from_v(const XBufferCore& src) {
            XBUFFER_DETAIL_CHANGE(*this, "clone_into() as its destination");
            if (this == &src)
                XBUFFER_VFAIL(XException, XErrc::invalid_state,
                    "clone_into(): source and destination are the same buffer");
            const size_type logical = buffer_.size();
            if (src.buffer_.size() == logical && src.send_flags_clear() && logical >= min_payload_size() && !split()) {
                const size_type used = src.arena()->used_end;
                const size_type dirty = tail_clean_from();
                if (scope_marks() != 0) [[unlikely]] end_lineage();
                advance_epoch();
                if (!buffer_.overwrite_in_place(src.buffer_.data(), used)) [[unlikely]] {
                    reset_arena(0);
                    XBUFFER_VFAIL(XBadAlloc, XErrc::out_of_storage, detail::arena_failure_message);
                }
                if (dirty > used) [[unlikely]] {
                    std::memset(buffer_.data() + used, 0, std::min(dirty, logical) - used);
                    forget_reset_dirt();
                }
                flags_.free_table_lost = false;
                flags_.typed_root_access_allowed = src.flags_.typed_root_access_allowed;
                root_key_ = src.root_key_;
                return detail::vok();
            }
            if (src.arena() && scope_refuses(src.arena()->used_end))
                XBUFFER_VFAIL(XException, XErrc::borrowed, scope_refused_message);
            XBUFFER_ROLLBACK_BEGIN
                const auto* sm = src.arena();
                if (!sm) XBUFFER_VFAIL(XException, XErrc::invalid_state, "clone_into(): source buffer has no arena");
                XBUFFER_VTRY(reinit_from_bytes(reinterpret_cast<const char*>(sm),
                                               static_cast<size_type>(sm->used_end)));
                XBUFFER_VTRY(copy_clone_state_v(src));
            XBUFFER_ROLLBACK_END(reset_arena(0))
            return detail::vok();
        }

    private:
        // The common clone_into: same logical length as src (two buffers made
        // alike) and src's free state exact: one copy of src's image (its
        // header carries the free state), typed state and root key along, the
        // old content past the image cleared. False: clone_state_general.
        XBUFFER_DETAIL_INLINE bool clone_in_place(const XBufferCore& src) {
            const size_type logical = buffer_.size();
            // A source with watched heads takes clone_state_general, which
            // copies the list (one test of both flags).
            if (this == &src || src.buffer_.size() != logical || !src.send_flags_clear() || logical < min_payload_size())
                return false;
            // src.size() >= 40: its header is there, and used_end <= size().
            const size_type used = src.arena()->used_end;
            const size_type dirty = tail_clean_from();
            if (scope_marks() != 0) [[unlikely]] {
                if (split()) return false;  // (its length counts the gap)
                end_lineage();
            }
            advance_epoch();
            if (!buffer_.overwrite_in_place(src.buffer_.data(), used)) [[unlikely]] {
                reset_arena(0);
                XBUFFER_THROW(XBadAlloc());
            }
            // A clone is src byte for byte past used_end too: clear what
            // the old content left there. Up to the logical length: past it
            // growth clears, and reclaim_tail_pages may have taken the pages.
            if (dirty > used) [[unlikely]] {
                std::memset(buffer_.data() + used, 0, std::min(dirty, logical) - used);
                forget_reset_dirt();
            }
            // A touch log describes the epoch it was made in: the new epoch
            // starts it over at its next use.
            flags_.free_table_lost = false;
            flags_.typed_root_access_allowed = src.flags_.typed_root_access_allowed;
            root_key_ = src.root_key_;
            return true;
        }
        XBUFFER_DETAIL_NOINLINE void clone_state_general(const XBufferCore& src) {
            if (this == &src) XBUFFER_THROW(XException(XErrc::invalid_state, "clone_into(): source and destination are the same buffer"));
            if (src.arena() && scope_refuses(src.arena()->used_end))
                XBUFFER_THROW(XException(XErrc::borrowed, scope_refused_message));
            XBUFFER_TRY {
                const auto* sm = src.arena();
                if (!sm) XBUFFER_THROW(XException(XErrc::invalid_state, "clone_into(): source buffer has no arena"));
                XBUFFER_VREQUIRE(reinit_from_bytes(reinterpret_cast<const char*>(sm),
                                                   static_cast<size_type>(sm->used_end)));
                copy_clone_state(src);
            } XBUFFER_CATCH(...) {
                reset_arena(0);
                XBUFFER_RETHROW;
            }
        }

    protected:
        // clone(): a new owner with src's maximum, policy, pool and pin.
        MaximumCapacity clone_capacity() const noexcept {
            return MaximumCapacity{buffer_.maximum_capacity(), packed_.growth_policy, buffer_.pool(),
                                   buffer_.pinned() ? XStorage::Pinned : XStorage::Auto};
        }

        // Empty arena: header only, no root, no free block. Zero tail invariant: every
        // logical byte at or past tail_clean_from() is zero (growth zeroes what it
        // exposes, used_end rises until a reset, loads zero past their used_end). With
        // XBUFFER_SCRUB_RESET that offset is used_end: the reset clears [header,
        // used_end). Without it the reset clears nothing and remembers how far the old
        // content reached (packed_.reset_dirty_end) until new blocks take those bytes. A
        // changed logical length leaves bytes for the regrowth to `logical` to zero.
        // noexcept: storage too small for a header leaves the owner without one.
        void reset_arena(size_type logical) noexcept {
            begin_reinit();
            // size() <= maximum_capacity(): the common reset (same logical
            // length) reads nothing past the owner's first line.
            if (logical == buffer_.size() && logical >= min_payload_size()) [[likely]] {
                clear_used_payload();
                return;
            }
            if (buffer_.maximum_capacity() < min_payload_size()) return;
            if (buffer_.size() < min_payload_size() && !buffer_.grow_to(min_payload_size())) return;
            if (buffer_.size() > min_payload_size()) buffer_.resize_logical(min_payload_size());
            forget_reset_dirt();  // all of it now lies past the logical length
            write_empty_header();
            if (logical > min_payload_size()) (void)buffer_.grow_to(std::min(logical, buffer_.maximum_capacity()));
        }

        XBUFFER_DETAIL_INLINE void clear_used_payload() noexcept {
            const auto used = used_end_clamped();
            if constexpr (detail::scrub_reset) {
                std::memset(buffer_.data() + min_payload_size(), 0, used - min_payload_size());
            } else {
                if (used > packed_.reset_dirty_end) packed_.reset_dirty_end = static_cast<std::uint32_t>(used);
#if defined(XBUFFER_STRESS_RELOCATE)
                // Stress mode: nothing may count on a block from the tail being
                // zero, so what the reset leaves is made unmistakable.
                std::memset(buffer_.data() + min_payload_size(), detail::stress_poison_byte, used - min_payload_size());
#endif
            }
            write_empty_header();
        }

        // The offset from which every logical byte is zero: used_end,
        // or the end of what a reset without XBUFFER_SCRUB_RESET left behind.
        size_type tail_clean_from() const noexcept {
            const auto used = static_cast<size_type>(arena()->used_end);
            if constexpr (detail::scrub_reset) return used;
            else return used > packed_.reset_dirty_end ? used : size_type(packed_.reset_dirty_end);
        }
        // The storage was replaced, or everything a reset left lies past the
        // logical length (the storage's zero_from covers it from there). Also
        // with XBUFFER_SCRUB_RESET, whose only mark is an open receive's
        // size (open_overwrite).
        void forget_reset_dirt() noexcept { packed_.reset_dirty_end = 0; }

        // An empty image: no root, no free block. The fingerprint words
        // are left as they are (a make<T>() writes them).
        void write_empty_header() noexcept {
            auto* sm = arena();
            sm->magic = image_magic;
            sm->used_end = root_at;
            sm->extent_count = 0;
            sm->free_dir = 0;
            sm->free_bytes = 0;
        }

        // Zero the bytes past a loaded used_end, so the invariant holds after
        // every load (a verified load has none; an unverified one may).
        void zero_past_used_end() noexcept {
            const auto used = static_cast<size_type>(arena()->used_end);
            if (used < buffer_.size()) std::memset(buffer_.data() + used, 0, buffer_.size() - used);
        }

        void advance_epoch() noexcept { ++m_epoch; }

        // relayout_advised's mark: the used size a relayout of this content gave or
        // would give, valid in the epoch it was set (a later one measures again).
        // Bit 31 is always set in the 32-bit tag, so a wrap never meets the unset 0
        // and at most makes one answer stale.
        static constexpr std::uint32_t relayout_epoch_tag(std::uint64_t epoch) noexcept {
            return static_cast<std::uint32_t>(epoch) | 0x80000000u;
        }
        bool relayout_mark_current() const noexcept { return relayout_epoch_ == relayout_epoch_tag(m_epoch); }
        // The current mark, reached: used_end is at least twice the mark.
        // Only with relayout_mark_current() and a verified root (so an arena).
        bool relayout_mark_reached() const noexcept {
            const std::uint64_t twice = 2u * std::uint64_t(relayout_mark_);
            return arena_unchecked()->used_end >= twice && (!split() || get_size() >= twice);
        }
        void set_relayout_mark(size_type mark) noexcept {
            relayout_mark_ = mark < (std::numeric_limits<std::uint32_t>::max)()
                ? static_cast<std::uint32_t>(mark) : (std::numeric_limits<std::uint32_t>::max)();
            relayout_epoch_ = relayout_epoch_tag(m_epoch);
        }
        // A delta was applied (its commit advanced the epoch): until the epoch
        // advances again the layout is the sender's, so relayout_for_growth
        // leaves it alone.
        // (The whole epoch, untagged: one store after the increment. A
        // commit advanced the epoch, so no applied delta leaves 0, a new
        // owner's epoch.)
        void note_delta_applied() noexcept { follow_epoch_ = m_epoch; }
        bool follows_delta() const noexcept { return m_epoch != 0 && follow_epoch_ == m_epoch; }

    private:
        // The watched heads (at most spare_watch_slots), by payload offset.
        struct SpareList {
            struct Entry {
                std::uint32_t head;   // payload offset of a container head
                std::uint32_t elem;   // its element size in bytes
                std::uint64_t spare;  // (capacity - size) * elem, as last read
            };
            std::uint64_t epoch = 0;  // the epoch of the content it was read from
            std::uint32_t count = 0;
            Entry entries[spare_watch_slots];
        };
        // The head at entry.head as the image holds it: true, with
        // entry.spare set, when size <= half the capacity and head and
        // block lie in [root_at, used). Reads nothing past used.
        static bool read_spare(const char* base, std::uint64_t used, SpareList::Entry& entry) noexcept {
            if (entry.head < root_at || std::uint64_t(entry.head) + 12u > used) return false;
            std::int32_t delta;
            std::uint32_t size, capacity;
            std::memcpy(&delta, base + entry.head, 4);
            std::memcpy(&size, base + entry.head + 4, 4);
            std::memcpy(&capacity, base + entry.head + 8, 4);
            if (delta == 0 || capacity == 0 || size > capacity / 2u) return false;
            const std::int64_t block = std::int64_t(entry.head) + delta;
            if (block < std::int64_t(root_at) ||
                std::uint64_t(block) + std::uint64_t(capacity) * entry.elem > used)
                return false;
            entry.spare = std::uint64_t(capacity - size) * entry.elem;
            return true;
        }
        void drop_spare_watch() noexcept {
            if (spare_list_) spare_list_->count = 0;
            unwatch_spare();
        }
        // The list was read from content of epoch `from`, which this owner
        // holds: carry it to the current epoch, or drop it when older.
        void retag_spare_list(std::uint64_t from) noexcept {
            if (spare_list_->epoch == from) spare_list_->epoch = m_epoch;
            else drop_spare_watch();
        }
        // swap(), after the flags went with the content and both epochs
        // advanced by one: each list follows its content.
        XBUFFER_DETAIL_COLD void swap_spare_lists(XBufferCore& other) noexcept {
            spare_list_.swap(other.spare_list_);
            if (spare_list_) retag_spare_list(other.m_epoch - 1u);
            if (other.spare_list_) other.retag_spare_list(m_epoch - 1u);
        }
        // move_from() into an owner that held nothing: other's list follows
        // its content here (both epochs advanced by one).
        XBUFFER_DETAIL_COLD void take_spare_list(XBufferCore& other) noexcept {
            spare_list_.swap(other.spare_list_);
            other.drop_spare_watch();
            if (spare_list_) retag_spare_list(other.m_epoch - 1u);
        }
        // A clone holds src's bytes: src's list applies to it as it is.
        XBUFFER_DETAIL_COLD void copy_spare_watch(const XBufferCore& src) noexcept {
            if (!src.spare_list_ || src.spare_list_->epoch != src.m_epoch) return;
            if (!spare_list_) {
                spare_list_.reset(new (std::nothrow) SpareList{});
                if (!spare_list_) return;
            }
            *spare_list_ = *src.spare_list_;
            spare_list_->epoch = m_epoch;
            if (spare_list_->count != 0) flags_.spare_watch |= spare_on; else unwatch_spare();
        }
        // Registers or refreshes the head at offset `head`; a full list
        // replaces its least-spare entry when this one has more. Without
        // host memory nothing is recorded (the free bytes alone decide).
        XBUFFER_DETAIL_COLD void note_spare(std::uint32_t head, std::uint32_t elem) noexcept {
            if (buffer_.size() < min_payload_size()) return;
            SpareList::Entry entry{head, elem, 0};
            if (!read_spare(buffer_.data(), used_end_clamped(), entry)) return;
            if (!spare_list_) {
                spare_list_.reset(new (std::nothrow) SpareList{});
                if (!spare_list_) return;
            }
            SpareList& list = *spare_list_;
            if (list.epoch != m_epoch) {
                list.count = 0;
                list.epoch = m_epoch;
            }
            flags_.spare_watch |= spare_on;
            for (std::uint32_t i = 0; i < list.count; ++i)
                if (list.entries[i].head == head) {
                    list.entries[i] = entry;
                    return;
                }
            std::uint32_t slot = list.count;
            if (slot == spare_watch_slots) {
                slot = 0;
                for (std::uint32_t i = 1; i < list.count; ++i)
                    if (list.entries[i].spare < list.entries[slot].spare) slot = i;
                if (list.entries[slot].spare >= entry.spare) return;
            } else {
                ++list.count;
            }
            list.entries[slot] = entry;
        }

    private:
        friend struct detail::VerifiedPathsAccess;
        friend struct detail::DeltaAccess;
        friend struct fixed_detail::StableEraseOwnerWitness;
        // The owner is 64-byte aligned and its first line holds what the
        // per-message paths touch: flags, epoch, root key (root<T>()'s fast
        // path) and the storage's base and size (at 24 and 32), for
        // root<T>(), reset<T>() and a fresh message's allocations. Growth
        // state and the owner record follow; keep this declaration order.
    protected:
        // The owner's flags, one 4-byte word that fills the bytes before
        // dirty_step_ (the first eight bytes have no padding, so Clang sets
        // them with one store: without that, P2996 swap<XUntypedBuffer> runs
        // one more instruction per call), and a move carries it with one
        // load and one store per side.
        // free_table_lost: a free block was lost or the content is
        // unverified; spare_watch: spare_list_ may hold heads (spare_on), or
        // the buffer is split (split_on), which every path that reads the
        // image has to look at too, or it got no control block when it needed
        // one (ctl_refused_on, a recorded failure).
        // save_small_into reads both in one load (send_flags_clear()).
        // hooks: what the allocator does besides its writes, one test for
        // it (alloc_hooked()): hook_touch, a touch log records them;
        // hook_tx, a transaction saves before them. Never 0 while either
        // holds (sync_hooks); it may stay set a little longer, which only
        // takes the allocator's checked path. It follows the content with
        // the touch log (a move or swap ends a transaction first).
        // typed_root_access_allowed: storage-associated access/schema state
        // belongs to the owner, so even transfers through XBufferCore cannot
        // leave derived flags behind.
        struct Flags {
            bool free_table_lost = false;
            std::uint8_t spare_watch = 0;
            std::uint8_t hooks = 0;
            bool typed_root_access_allowed = true;
        };
        static_assert(sizeof(Flags) == 4);
        static constexpr std::uint8_t spare_on = 1, split_on = 2, ctl_refused_on = 4;  // Flags::spare_watch
        void unwatch_spare() noexcept { flags_.spare_watch &= static_cast<std::uint8_t>(~spare_on); }
        // The hooks byte, and a moved-from owner's flags without it, as words.
        static constexpr std::uint32_t flags_hooks_bits = std::bit_cast<std::uint32_t>(Flags{false, 0, 0xff, false});
        static constexpr std::uint32_t flags_moved_from_bits = std::bit_cast<std::uint32_t>(Flags{false, 0, 0, true});
        alignas(64) Flags flags_;

    private:
        // Next growth step below zero_from() (extend_allocation).
        std::uint32_t dirty_step_ = first_dirty_step;
        std::uint64_t m_epoch = 0;
        // The root type the content admits typed access for (root<T>()
        // compares it and reads root_at): set by make<T>(), a verified load,
        // reload or delta of T, reset<T>() and clone; null for empty or
        // unverified content. Set only with typed access, a root of the type
        // at root_at and its fingerprint (named types). Kept while the type
        // is.
        const RootKey* root_key_ = nullptr;
        detail::VirtualMemoryStorage buffer_;
        OwnerRecordPtr owner_record_;

    private:
        uint64_t dirty_epoch_ = 0;  // m_epoch when dirty_step_ was last reset
        // Touch marks (detail::DeltaTouchLog), made by the first pairing
        // delta; the allocator records its writes there. Follows the
        // content; fills the padding before packed_.
        std::unique_ptr<detail::DeltaTouchLog> touch_log_;
        // relayout_advised's mark and one past its epoch (low 32 bits; 0:
        // none): one zero word for a new owner. Never moved with the
        // content (a move or swap advances the epoch).
        std::uint32_t relayout_mark_ = 0;
        std::uint32_t relayout_epoch_ = 0;
        // The epoch of the last delta applied (note_delta_applied; 0: none).
        // Never moved with the content.
        std::uint64_t follow_epoch_ = 0;
        // The undo log of a transaction on this owner (transact; null:
        // none). Fills padding; stays with this object, not the content.
        detail::TxLog* tx_ = nullptr;
        // Image bytes the refused operations of the last such scope need
        // (refuse_in_scope). Fills padding too.
        std::uint32_t refused_need_ = 0;
        // A split buffer's state (open_window; also a copy's, open_copy). It
        // follows the content. Fills padding too.
        Split* split_ = nullptr;
        // Three small members in one 8-byte word: a move or swap carries
        // them with one load and one store per side. It starts ctl_'s line,
        // which reset and reload read anyway. No padding (copied as one
        // integer).
        struct Packed {
            XGrowPolicy growth_policy = XGrowPolicy::InPlace;
            // An open pin scope (mirrors ctl_->borrow, or a bare scope).
            bool pinned = false;
            // ctl_ or handoff_ is set, or a block was refused (ctl_refused):
            // edit's fast entry and a bare scope's close read it with the pin
            // flag (sync_blocked keeps it).
            std::uint8_t blocked = 0;
            // The quarantine holds blocks: a bare scope's close releases them.
            std::uint8_t quarantined = 0;
            // [used_end, reset_dirty_end) may be nonzero: content a reset
            // discarded uncleared (0 with XBUFFER_SCRUB_RESET).
            std::uint32_t reset_dirty_end = 0;
        };
        static_assert(sizeof(Packed) == sizeof(std::uint64_t) && std::has_unique_object_representations_v<Packed>);
        alignas(64) Packed packed_;
        // A split buffer's state (split_).
        struct Split {
            detail::SplitMap map;
            detail::SplitWindow windows[detail::SplitMap::capacity];
            // The image offset where the blocks ended when window k opened:
            // what the storage before it holds, with the block that went on
            // in the window (carry_tail).
            std::uint32_t written[detail::SplitMap::capacity];
            detail::VirtualMemoryStorage::Extent home;  // the slot's own
            // The image in one piece, for what reads it inside the scope
            // (WholeImage), and what the slot's owner keeps meanwhile.
            detail::VirtualMemoryStorage whole;
            OwnerRecordPtr record;
            Flags flags;
            bool entered = false;
            WholeImage* reader = nullptr;  // the one that entered
            XBufferCore* core = nullptr;   // the content's owner
            // The control block of a buffer that had none (make_ctl), got
            // before the split: a move or swap inside the scope then always
            // takes the scope along, and plain references go on pointing at
            // the parts. Unused, it goes back with the split.
            detail::XCtl* block = nullptr;

            detail::SplitWindow& last() noexcept { return windows[map.count - 1u]; }
            // The image offset where window k's blocks end.
            size_type end_of(unsigned k, size_type used) const noexcept {
                return k + 1u < map.count ? map.parts[k + 1u].from() : used;
            }
        };
        // The lineage's control block, and blocks retired inside a pin scope
        // (payload offset << 32 | bytes).
        detail::XCtl* ctl_ = nullptr;
        std::vector<std::uint64_t> quarantine_;
        // Largest quarantine list (entries) kept between pin scopes: 8 KiB.
        static constexpr std::size_t quarantine_keep_max = 1024;
        // The block that took over a bare scope on this owner (made inside
        // it); the scope closes on it. It stays with this object, not the
        // content.
        detail::XCtl* handoff_ = nullptr;
        // The spare watch's heads (note_spare); host only, allocated by the
        // first registration.
        std::unique_ptr<SpareList> spare_list_;
#if XBUFFER_USE_CHECK
        // The thread inside an operation that keeps this object in use, and
        // the number of XBorrowedWire objects of it.
        mutable detail::ThreadGate thread_gate_;
#endif
    };
} // namespace xbuffer

#endif // XBUFFER_ARENA_HPP
