#pragma once
// Compiler and platform detection, the attribute macros and the build
// switches with their defaults: every XBuffer header takes them from here.
// C++17; includes only xbuffer_version.hpp (the version macros).
#include "xbuffer_version.hpp"

// ---- Old switch names -----------------------------------------------------------
// Before 2.0.0 the switches were XOFFSET_*. An old -DXOFFSET_...= would be ignored
// silently, so a build that defines a documented switch under its old name stops here.
#if defined(XOFFSET_CHECK_SORTED) || defined(XOFFSET_CHECK_UPLINK) || defined(XOFFSET_FORCE_FULL_CHECK) || \
    defined(XOFFSET_HARDENED) || defined(XOFFSET_NO_CONFIG_CHECK) || defined(XOFFSET_NO_EXCEPTIONS) || \
    defined(XOFFSET_PIN_QUARANTINE) || defined(XOFFSET_SAVE_SELF_CHECK) || defined(XOFFSET_SCRUB_ERASED) || \
    defined(XOFFSET_SCRUB_PADDING) || defined(XOFFSET_SCRUB_POPPED) || defined(XOFFSET_SCRUB_RESET) || \
    defined(XOFFSET_SLOT_MAX_BYTES) || defined(XOFFSET_SLOT_RETAIN_BYTES) || defined(XOFFSET_SYNC_CHECKS) || \
    defined(XOFFSET_THREAD_CACHES) || defined(XOFFSET_USE_PMR) || defined(XOFFSET_DEFAULT_MAXIMUM_CAPACITY) || \
    defined(XOFFSET_OWNER_MAP_SHARED) || defined(XOFFSET_REJECT_IMPLICIT_PADDING) || \
    defined(XOFFSET_SCHEMA_BACKEND_DESCRIBE)
#  error "XBuffer: a switch is defined under its old name XOFFSET_*; the library is XBuffer since 2.0.0 and the switch is now XBUFFER_* (same suffix, CHANGELOG 'Renamed to XBuffer')"
#endif

// ---- Platform ---------------------------------------------------------------
// 64-bit or 32-bit little-endian, with the scalar representation every
// supported ABI shares: xbuffer_arena.hpp refuses anything else at compile
// time. Big-endian hosts build only with XBUFFER_PORTABLE=1
// (contrib/portable/README.md); on a little-endian host the switch changes
// nothing.
#ifndef XBUFFER_PORTABLE
#  define XBUFFER_PORTABLE 0
#endif
// A big-endian host keeps its images in host order (contrib/portable converts
// at the boundary). GCC and Clang name the byte order; MSVC targets are
// little-endian.
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#  define XBUFFER_DETAIL_BIG_ENDIAN 1
#else
#  define XBUFFER_DETAIL_BIG_ENDIAN 0
#endif

#if defined(_WIN32)
// The lean <windows.h>, without min/max: no rpcndr.h (`small`, `hyper`), winsock.h or
// shellapi.h behind a client's back. Both macros are set only for this include; a
// client that needs more includes those headers itself (or <windows.h> first).
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#    define XBUFFER_DETAIL_UNDEF_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#    define XBUFFER_DETAIL_UNDEF_NOMINMAX
#  endif
#  include <windows.h>
#  ifdef XBUFFER_DETAIL_UNDEF_LEAN_AND_MEAN
#    undef WIN32_LEAN_AND_MEAN
#    undef XBUFFER_DETAIL_UNDEF_LEAN_AND_MEAN
#  endif
#  ifdef XBUFFER_DETAIL_UNDEF_NOMINMAX
#    undef NOMINMAX
#    undef XBUFFER_DETAIL_UNDEF_NOMINMAX
#  endif
#endif

// ---- Exceptions ---------------------------------------------------------------
// On (the default when available): every failure throws; the try_* receive
// entries return the code and message. Off (-fno-exceptions, /EHs-c-,
// -DXBUFFER_NO_EXCEPTIONS=1): the receive path returns its first failure to the
// try_* entry and any other failure calls the fatal handler.
#if !defined(XBUFFER_NO_EXCEPTIONS)
#  if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
#    define XBUFFER_NO_EXCEPTIONS 0
#  else
#    define XBUFFER_NO_EXCEPTIONS 1
#  endif
#endif
#if !XBUFFER_NO_EXCEPTIONS && !(defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND))
#  error "XBUFFER_NO_EXCEPTIONS=0 requires a build with exceptions enabled"
#endif

// ---- Attributes ---------------------------------------------------------------
// Forced inlining, and its opposite. COLD also tells GCC and Clang that the
// call is rare (MSVC has only noinline).
#if defined(_MSC_VER) && !defined(__clang__)
#define XBUFFER_DETAIL_INLINE __forceinline
#define XBUFFER_DETAIL_NOINLINE __declspec(noinline)
#define XBUFFER_DETAIL_COLD __declspec(noinline)
#define XBUFFER_DETAIL_LAMBDA_INLINE [[msvc::forceinline]]
#elif defined(__GNUC__) || defined(__clang__)
#define XBUFFER_DETAIL_INLINE inline __attribute__((always_inline))
#define XBUFFER_DETAIL_NOINLINE __attribute__((noinline))
#define XBUFFER_DETAIL_COLD __attribute__((noinline, cold))
// A lambda's call operator inlined (written after its parameter list).
#define XBUFFER_DETAIL_LAMBDA_INLINE __attribute__((always_inline))
#else
#define XBUFFER_DETAIL_INLINE inline
#define XBUFFER_DETAIL_NOINLINE
#define XBUFFER_DETAIL_COLD
#define XBUFFER_DETAIL_LAMBDA_INLINE
#endif
// An empty member that takes no storage. Every compiler on the MSVC ABI (cl,
// clang-cl, clang --target=*-windows-msvc) ignores the standard spelling and
// takes only msvc::, so key on _MSC_VER alone.
#if defined(_MSC_VER)
#define XBUFFER_DETAIL_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
#define XBUFFER_DETAIL_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif
// A value the optimizer must take as it is, in one register: a pointer that
// several loads use stays one address instead of being selected again for
// each (LLVM folds an offset into a select of a string's two buffers).
#if defined(__GNUC__) || defined(__clang__)
#define XBUFFER_DETAIL_OPAQUE(value) __asm__("" : "+r"(value))
#else
#define XBUFFER_DETAIL_OPAQUE(value) ((void)0)
#endif

// Inlining that GCC 16 does on its own in C++26 mode but not in C++23 (it
// keeps these out of line in push_back: +7% instructions on reloc.hero
// push_back_grow). Forced only for GCC below C++26: C++26 machine code is
// unchanged, and Clang inlines less around them when they are forced.
#if __cplusplus <= 202302L && defined(__GNUC__) && !defined(__clang__)
#define XBUFFER_DETAIL_INLINE_GCC_BELOW_26 XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_GCC_BELOW_26
#endif

// Forced inlining for Clang only, where its inline cost model stops at a
// function that GCC still inlines (the flat map and set erase).
#if defined(__clang__)
#define XBUFFER_DETAIL_INLINE_CLANG XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_CLANG inline
#endif

// Kept out of line for Clang only, where inlining a function can make Clang
// keep its caller out of line in turn (assign_trivial_copy); GCC inlines both.
#if defined(__clang__)
#define XBUFFER_DETAIL_NOINLINE_CLANG XBUFFER_DETAIL_NOINLINE
#else
#define XBUFFER_DETAIL_NOINLINE_CLANG inline
#endif

// Kept out of line for GCC only, where inlining a function into its one
// caller can stop GCC inlining a callee it inlined before (write_wire_body);
// forced out of line, Clang runs more instructions (P2996 slg.C.snapshot
// +164 Ir).
#if defined(__GNUC__) && !defined(__clang__)
#define XBUFFER_DETAIL_NOINLINE_GCC XBUFFER_DETAIL_NOINLINE inline
#else
#define XBUFFER_DETAIL_NOINLINE_GCC inline
#endif

// Forced inlining for MSVC only, where its inline cost model stops at flat-map
// insert/erase helpers that GCC and Clang already inline.
#if defined(_MSC_VER) && !defined(__clang__)
#define XBUFFER_DETAIL_INLINE_MSVC XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_MSVC inline
#endif

// Forced inlining only without exceptions (the inline-string check of the
// wire validation; see validate_wire_element).
#if XBUFFER_NO_EXCEPTIONS
#define XBUFFER_DETAIL_INLINE_NO_EXCEPTIONS XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_NO_EXCEPTIONS inline
#endif

// A cache prefetch hint for reading (rw 0) or writing (rw 1). PREFETCH is
// emitted by GCC and Clang only; PREFETCH_WITH_MSVC also by MSVC on x64 (the
// delta and receiver loops).
#if defined(__GNUC__) || defined(__clang__)
#define XBUFFER_DETAIL_PREFETCH(p, rw) __builtin_prefetch((p), (rw))
#define XBUFFER_DETAIL_PREFETCH_WITH_MSVC(p, rw) __builtin_prefetch((p), (rw))
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))
#include <intrin.h>
#define XBUFFER_DETAIL_PREFETCH(p, rw) ((void)(p))
#define XBUFFER_DETAIL_PREFETCH_WITH_MSVC(p, rw) \
    ((rw) ? _m_prefetchw(const_cast<void*>(static_cast<const void*>(p))) \
          : _mm_prefetch(reinterpret_cast<const char*>(p), _MM_HINT_T0))
#else
#define XBUFFER_DETAIL_PREFETCH(p, rw) ((void)(p))
#define XBUFFER_DETAIL_PREFETCH_WITH_MSVC(p, rw) ((void)(p))
#endif

// An assumption the optimizer may use.
#if defined(_MSC_VER) && !defined(__clang__)
#define XBUFFER_DETAIL_ASSUME(x) __assume(x)
#elif defined(__clang__)
#define XBUFFER_DETAIL_ASSUME(x) __builtin_assume(x)
#elif defined(__GNUC__)
// Not [[assume]]: GCC outlines its expression and passes the address of the
// enclosing object, which keeps a proxy in memory (dead stores every op).
#define XBUFFER_DETAIL_ASSUME(x) do { if (!(x)) __builtin_unreachable(); } while (0)
#else
#define XBUFFER_DETAIL_ASSUME(x) ((void)0)
#endif

// Branch hints for the C++17 OS layer headers (version, error, slot_storage,
// virtual_memory, this one). C++17 compilers warn on the C++20 attributes (MSVC
// C5051, Clang -Wc++20-attribute-extensions), so those headers use these macros.
#if defined(__cplusplus) && __cplusplus >= 202002L
#  define XBUFFER_DETAIL_LIKELY [[likely]]
#  define XBUFFER_DETAIL_UNLIKELY [[unlikely]]
#else
#  define XBUFFER_DETAIL_LIKELY
#  define XBUFFER_DETAIL_UNLIKELY
#endif

// A loop that usually runs one to three times: no vector code (its prologue
// and epilogue cost more than the loop).
#if !defined(XBUFFER_DETAIL_NOVECTOR)
#  if defined(__clang__)
#    define XBUFFER_DETAIL_NOVECTOR _Pragma("clang loop vectorize(disable)")
#  elif defined(__GNUC__) && __GNUC__ >= 14
#    define XBUFFER_DETAIL_NOVECTOR _Pragma("GCC novector")
#  elif defined(_MSC_VER)
#    define XBUFFER_DETAIL_NOVECTOR __pragma(loop(no_vector))
#  else
#    define XBUFFER_DETAIL_NOVECTOR
#  endif
#endif
// The same before a do-while loop. GCC 14 ignores the pragma there in a
// template and warns ("ignoring loop annotation", an error under -Werror).
#if !defined(XBUFFER_DETAIL_NOVECTOR_DO)
#  if defined(__GNUC__) && !defined(__clang__) && __GNUC__ == 14
#    define XBUFFER_DETAIL_NOVECTOR_DO
#  else
#    define XBUFFER_DETAIL_NOVECTOR_DO XBUFFER_DETAIL_NOVECTOR
#  endif
#endif

// [[indeterminate]] (C++26) where the compiler has it: an automatic variable
// whose bytes are written before they are read does not get the erroneous-
// behaviour fill (GCC 16 zeroes it; Clang without the attribute does not).
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(indeterminate)
#define XBUFFER_INDETERMINATE [[indeterminate]]
#endif
#endif
#ifndef XBUFFER_INDETERMINATE
#define XBUFFER_INDETERMINATE
#endif

// ---- Hardening switches (docs/V2_THREAT_MODEL.md, section 4.1) -----------
// These cost time on the mutate and send paths and guard only against stale bytes on the wire (T5) or a
// caller's own mistake, so each is OFF unless asked: -DXBUFFER_<NAME>=1, or -DXBUFFER_HARDENED=1 for every one
// not set. They change inline functions: define them alike in every TU (else the program fails to link, see
// "Configuration check" below). save_compact writes no holes and zeroes slack and string tails regardless; it
// copies records' implicit padding as is (T5).
//   XBUFFER_SCRUB            the four XBUFFER_SCRUB_* below at once: what a program that sends to clients turns
//                            on, and what a type marked XBUFFER_CLIENT_VISIBLE asks for.
//   XBUFFER_SCRUB_POPPED     M4: pop_back() zeroes the removed element.
//   XBUFFER_SCRUB_ERASED     M4: clear(), shrinking resize(), erase and shorter assignments zero what
//                            they vacate.
//   XBUFFER_SCRUB_PADDING    M6: padding inside stored elements is zeroed when constructed or copied.
//   XBUFFER_PIN_QUARANTINE   a block retired inside an edit() / read() scope is not reused before it
//                            closes, so an invalidated plain reference still reads old bytes. In any pin
//                            scope the image, delta and clone entries refuse with borrowed
//                            (XBufferCore::refuse_pinned_emit); save_compact is allowed.
//   XBUFFER_SAVE_SELF_CHECK  save_verified(_into) re-checks the arena header and that the output does not
//                            overlap the source.
//   XBUFFER_SCRUB_RESET      reset() zeroes the payload it discards. Off: old bytes stay past the new
//                            used_end and the next blocks' slack and padding carry them.
// Not a switch, because deltas rely on it (holes are zero on both sides): a retired block is always zeroed
// (M3).
//
// A precondition check, off for the same reason, on without NDEBUG too:
//   XBUFFER_CHECK_SORTED     XMap / XSet assign_sorted() throw invalid_argument, the container unchanged,
//                            on input that is not strictly ascending. Off: lookups of such a container miss.
//
// One check is ON by default, because without it any client can make a server read or write outside the
// wire:
//   XBUFFER_CHECK_UPLINK     XReceiver<XLink::from_client> checks by default (bounds for view(), full for
//                            a mutable result) and refuses XCheck::admit. =0, for clients that are the
//                            deployment's own code over a protected transport: a client link defaults to
//                            admit like trusted links; bounds and full remain per call. XBUFFER_HARDENED
//                            does not change it.
#ifndef XBUFFER_HARDENED
#  define XBUFFER_HARDENED 0
#endif
#ifndef XBUFFER_SCRUB
#  define XBUFFER_SCRUB XBUFFER_HARDENED
#endif
#ifndef XBUFFER_SCRUB_POPPED
#  define XBUFFER_SCRUB_POPPED XBUFFER_SCRUB
#endif
#ifndef XBUFFER_SCRUB_ERASED
#  define XBUFFER_SCRUB_ERASED XBUFFER_SCRUB
#endif
#ifndef XBUFFER_SCRUB_PADDING
#  define XBUFFER_SCRUB_PADDING XBUFFER_SCRUB
#endif
#ifndef XBUFFER_PIN_QUARANTINE
#  define XBUFFER_PIN_QUARANTINE XBUFFER_HARDENED
#endif
#ifndef XBUFFER_SAVE_SELF_CHECK
#  define XBUFFER_SAVE_SELF_CHECK XBUFFER_HARDENED
#endif
#ifndef XBUFFER_SCRUB_RESET
#  define XBUFFER_SCRUB_RESET XBUFFER_SCRUB
#endif
#ifndef XBUFFER_CHECK_UPLINK
#  define XBUFFER_CHECK_UPLINK 1
#endif
#ifndef XBUFFER_CHECK_SORTED
#  if XBUFFER_HARDENED || !defined(NDEBUG)
#    define XBUFFER_CHECK_SORTED 1
#  else
#    define XBUFFER_CHECK_SORTED 0
#  endif
#endif

// ---- Debug checks -------------------------------------------------------------
// On by default without NDEBUG.
//   XBUFFER_SYNC_CHECKS           the shared publisher's consistency checks, and a receiver cursor used
//                                 by two applies at once.
//   XBUFFER_MOVE_OWNERSHIP_CHECKS a move assignment stealing a container's tree first excludes that
//                                 either head lies inside the other's tree; release builds rely on the
//                                 caller not moving a container into or out of its own subobject.
#if !defined(XBUFFER_SYNC_CHECKS)
#  if defined(NDEBUG)
#    define XBUFFER_SYNC_CHECKS 0
#  else
#    define XBUFFER_SYNC_CHECKS 1
#  endif
#endif
#if !defined(XBUFFER_MOVE_OWNERSHIP_CHECKS)
#  if defined(NDEBUG)
#    define XBUFFER_MOVE_OWNERSHIP_CHECKS 0
#  else
#    define XBUFFER_MOVE_OWNERSHIP_CHECKS 1
#  endif
#endif
// The two rules a buffer's user keeps: one thread per buffer (USER_GUIDE 3.6), and no change while an
// XBorrowedWire of it exists (USER_GUIDE 4.6). Off by default in every build, NDEBUG or not; turn it on in
// every unit of a debug or test build:
//   XBUFFER_USE_CHECK             Threads: an operation that keeps a buffer in use while it runs (an edit(),
//                                 read() or build() scope, transact(), a proxy batch, a proxy write that
//                                 allocates, save_delta_into, apply_delta_verified, touch) marks the buffer
//                                 with its thread; another thread that starts one of these, makes a proxy (root(),
//                                 ref()), saves, clones, moves or destroys the buffer meanwhile stops the
//                                 program (the fatal handler with XErrc::borrowed, then abort). The same
//                                 thread may nest them. With none running, another thread may take the
//                                 buffer over. Borrowed wires: each XBorrowedWire is counted on its buffer
//                                 and holds a digest of the borrowed content. The program stops the same
//                                 way when an operation would change the buffer meanwhile (edit(), a proxy
//                                 write that allocates, reset(), grow(), a reload, a move, the
//                                 destruction, ...), when the content is found changed as an XBorrowedWire
//                                 ends, and when an edit() scope or a batch ends before the XBorrowedWire
//                                 made in it. The check adds a member to every buffer, so it is part of the
//                                 configuration check below. It does not follow NDEBUG: in a program that
//                                 links units built with and without NDEBUG, the start and the end of one
//                                 operation could run function bodies of different settings and leave a
//                                 stale mark, which would stop the program for nothing.
// XBUFFER_STRESS_RELOCATE (this repository's test builds) moves the payload when a read() scope closes, which
// the library itself never does; it turns the check on by default, so that a buffer with borrowed bytes stays.
#if !defined(XBUFFER_USE_CHECK)
#  if defined(XBUFFER_STRESS_RELOCATE)
#    define XBUFFER_USE_CHECK 1
#  else
#    define XBUFFER_USE_CHECK 0
#  endif
#endif
// XReceiver: every admit runs the full check instead (a sender bug is then
// rejected rather than used). Also on under AddressSanitizer or ThreadSanitizer.
#ifndef XBUFFER_FORCE_FULL_CHECK
#  if !defined(NDEBUG) || defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#    define XBUFFER_FORCE_FULL_CHECK 1
#  elif defined(__has_feature)
#    if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#      define XBUFFER_FORCE_FULL_CHECK 1
#    endif
#  endif
#  ifndef XBUFFER_FORCE_FULL_CHECK
#    define XBUFFER_FORCE_FULL_CHECK 0
#  endif
#endif

// ---- Per-thread caches -----------------------------------------------------
// Free slots, free control blocks and idle windows each have a trivial
// thread_local flag that their cache clears on thread exit, so late destructors
// take the global path. GCC on MinGW and Cygwin emulates TLS: blocks can be freed before
// thread_local destructors run and a late access gets a fresh block, so
// neither is reliable and those targets use only the global structures. Clang
// on MinGW has native TLS and keeps them.
#ifndef XBUFFER_THREAD_CACHES
#  if (defined(__MINGW32__) || defined(__CYGWIN__)) && defined(__GNUC__) && !defined(__clang__)
#    define XBUFFER_THREAD_CACHES 0
#  else
#    define XBUFFER_THREAD_CACHES 1
#  endif
#endif

// ---- Validation scratch memory resource (optional std::pmr) ----------------
// Verification needs an allocate/deallocate hook only for payloads past the
// 32 KiB inline bitmap without retained scratch. Apple's libc++ exports
// std::pmr only from macOS 14 / iOS 17 / tvOS 17 / watchOS 10; below that (or
// with -DXBUFFER_USE_PMR=0) a header-only XMemoryResource over operator
// new/delete is used.
#if defined(__APPLE__)
#  include <version>
#  if defined(_LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS)
#    define XBUFFER_DETAIL_APPLE_SYSTEM_LIBCXX _LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS
#  elif defined(_LIBCPP_VERSION) && !defined(_LIBCPP_HAS_NO_VENDOR_AVAILABILITY_ANNOTATIONS)
#    define XBUFFER_DETAIL_APPLE_SYSTEM_LIBCXX 1
#  else
#    define XBUFFER_DETAIL_APPLE_SYSTEM_LIBCXX 0
#  endif
#else
#  define XBUFFER_DETAIL_APPLE_SYSTEM_LIBCXX 0
#endif

#if XBUFFER_DETAIL_APPLE_SYSTEM_LIBCXX && ( \
    (defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ < 140000) || \
    (defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__ < 170000) || \
    (defined(__ENVIRONMENT_TV_OS_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_TV_OS_VERSION_MIN_REQUIRED__ < 170000) || \
    (defined(__ENVIRONMENT_WATCH_OS_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_WATCH_OS_VERSION_MIN_REQUIRED__ < 100000))
#  define XBUFFER_DETAIL_APPLE_PMR_AVAILABLE 0
#else
#  define XBUFFER_DETAIL_APPLE_PMR_AVAILABLE 1
#endif

#if !defined(XBUFFER_USE_PMR)
#  if !XBUFFER_DETAIL_APPLE_PMR_AVAILABLE
#    define XBUFFER_USE_PMR 0
#  elif defined(__has_include)
#    if __has_include(<memory_resource>)
#      define XBUFFER_USE_PMR 1
#    else
#      define XBUFFER_USE_PMR 0
#    endif
#  else
#    define XBUFFER_USE_PMR 1
#  endif
#endif

#if XBUFFER_USE_PMR && !XBUFFER_DETAIL_APPLE_PMR_AVAILABLE
#  error "XBUFFER_USE_PMR=1 needs macOS 14 / iOS 17 / tvOS 17 / watchOS 10 or newer (std::pmr in the Apple system libc++); omit XBUFFER_USE_PMR or set -DXBUFFER_USE_PMR=0 for older Apple targets"
#endif

// Floating-point std::to_chars is exported by Apple's system libc++ starting
// from macOS 13.3 / iOS 16.3 / tvOS 16.3 / watchOS 9.4.
#if XBUFFER_DETAIL_APPLE_SYSTEM_LIBCXX && ( \
    (defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ < 130300) || \
    (defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__ < 160300) || \
    (defined(__ENVIRONMENT_TV_OS_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_TV_OS_VERSION_MIN_REQUIRED__ < 160300) || \
    (defined(__ENVIRONMENT_WATCH_OS_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_WATCH_OS_VERSION_MIN_REQUIRED__ < 90400))
#  define XBUFFER_DETAIL_TO_CHARS_FLOAT 0
#else
#  define XBUFFER_DETAIL_TO_CHARS_FLOAT 1
#endif

// ---- Storage sizes -----------------------------------------------------------
// The slot slab, the relocating buffer's later reservations and the
// retired-block discard (xbuffer_slot_storage.hpp, xbuffer_arena.hpp;
// docs/USER_GUIDE.md 3.4).
#ifndef XBUFFER_SLOT_MAX_BYTES
#  define XBUFFER_SLOT_MAX_BYTES (256u * 1024u)
#endif
// Where a relocating buffer goes when its first reservation is full: 0 is
// its whole maximum (servers: one move), otherwise that many bytes, then
// doubling (phones: iOS without the extended virtual addressing entitlement
// has about 7 GiB; 32-bit hosts have 4 GiB of address space in all).
#ifndef XBUFFER_RELOCATE_STEP_BYTES
#  if (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 4) || (defined(_WIN32) && !defined(_WIN64))
#    define XBUFFER_RELOCATE_STEP_BYTES (4u * 1024u * 1024u)
#  elif defined(__ANDROID__)
#    define XBUFFER_RELOCATE_STEP_BYTES (64u * 1024u * 1024u)
#  elif defined(__APPLE__)
#    include <TargetConditionals.h>
#    if TARGET_OS_IPHONE
#      define XBUFFER_RELOCATE_STEP_BYTES (16u * 1024u * 1024u)
#    else
#      define XBUFFER_RELOCATE_STEP_BYTES 0u
#    endif
#  else
#    define XBUFFER_RELOCATE_STEP_BYTES 0u
#  endif
#endif
#ifndef XBUFFER_SLOT_RETAIN_BYTES
#  define XBUFFER_SLOT_RETAIN_BYTES (64u * 1024u * 1024u)
#endif
// A retired arena block of at least this many bytes gives its whole pages
// back to the OS instead of being cleared with memset (Linux; 0 disables).
// Arena storage is always private anonymous memory (VM owner or slot), so the
// pages read back as zero, which is what the M3 hole rule needs.
#ifndef XBUFFER_RETIRE_DISCARD_BYTES
#  define XBUFFER_RETIRE_DISCARD_BYTES (16u * 1024u)
#endif

// The switches as constants: code tests them with if constexpr, so each
// switch has one #if (its definition above).
namespace xbuffer::detail {
inline constexpr bool scrub_popped = XBUFFER_SCRUB_POPPED != 0;
inline constexpr bool scrub_erased = XBUFFER_SCRUB_ERASED != 0;
inline constexpr bool scrub_reset = XBUFFER_SCRUB_RESET != 0;
inline constexpr bool scrub_padding = XBUFFER_SCRUB_PADDING != 0;
inline constexpr bool pin_quarantine = XBUFFER_PIN_QUARANTINE != 0;
inline constexpr bool save_self_check = XBUFFER_SAVE_SELF_CHECK != 0;
inline constexpr bool check_sorted = XBUFFER_CHECK_SORTED != 0;
inline constexpr bool use_check = XBUFFER_USE_CHECK != 0;
} // namespace xbuffer::detail

// ---- Configuration check ------------------------------------------------------
// The switches and sizes above change inline functions and shared storage layout, so every TU must see the
// same values: otherwise the linker keeps one copy of each inline function and a unit silently runs code
// built for another configuration (a scrub skipped, a slot freed to the wrong class). Two XBuffer versions in
// one program are the same ODR violation, so the version (major, minor, patch, prerelease) is one of the
// values. A program whose units disagree is refused:
//   ELF (Linux, Android), GCC and Clang: no link. Each unit instantiates config_guard<values...>, defining
//     the hidden symbol
//     XBUFFER_CONFIG_MISMATCH__same_XBuffer_version_and_XBUFFER_switches_in_every_translation_unit
//     in its COMDAT group; disagreeing units bring two groups and a duplicate symbol (with LTO the
//     assembler reports it). Values are template arguments, so 262144u and (256u * 1024u) agree. Costs a
//     one-instruction function and a pointer.
//   MSVC and clang-cl: no link. #pragma detect_mismatch, LNK2038 naming the setting (XBUFFER_VERSION for the
//     version). It compares macro text, so spell values alike. Costs nothing.
//   Mach-O (Apple), no COMDAT groups: stops at startup. Each unit's static initializer compares
//     config_tag<values...>::id with the first unit's and, if they differ, writes "XBuffer configuration
//     mismatch" to stderr and aborts before main.
// Frozen from 2.0.0: the ELF symbol, the detect_mismatch key "XBUFFER_VERSION" and, on Apple,
// detail::config_first (a hidden inline const char*). Releases in one program are checked against each other
// only through them; a rename would silently end that, which no test within one header set can see.
// No data path changes. The check is per linked image: a shared library may have its own configuration if
// no XBuffer object crosses its boundary. NDEBUG-only checks (CHECK_SORTED, SYNC_CHECKS,
// MOVE_OWNERSHIP_CHECKS, FORCE_FULL_CHECK) are not part of it, so debug and release units may link.
// XBUFFER_USE_CHECK is (it adds a member to every buffer); it is 0 unless set, so this still holds.
// -DXBUFFER_NO_CONFIG_CHECK=1 leaves it out (GCC on MinGW and Cygwin always does).
#define XBUFFER_DETAIL_STR2(...) #__VA_ARGS__
#define XBUFFER_DETAIL_STR(x) XBUFFER_DETAIL_STR2(x)
#if !defined(XBUFFER_NO_CONFIG_CHECK)
#  if (defined(__MINGW32__) || defined(__CYGWIN__)) && !defined(_MSC_VER)
#    define XBUFFER_NO_CONFIG_CHECK 1
#  else
#    define XBUFFER_NO_CONFIG_CHECK 0
#  endif
#endif
#define XBUFFER_DETAIL_CONFIG_VALUES                                                         \
    XBUFFER_SCRUB_POPPED != 0, XBUFFER_SCRUB_ERASED != 0, XBUFFER_SCRUB_PADDING != 0,        \
    XBUFFER_PIN_QUARANTINE != 0, XBUFFER_SAVE_SELF_CHECK != 0, XBUFFER_SCRUB_RESET != 0,     \
    XBUFFER_CHECK_UPLINK != 0, XBUFFER_USE_PMR != 0, XBUFFER_NO_EXCEPTIONS != 0,             \
    XBUFFER_THREAD_CACHES != 0, XBUFFER_SLOT_MAX_BYTES, XBUFFER_RELOCATE_STEP_BYTES,         \
    XBUFFER_SLOT_RETAIN_BYTES, XBUFFER_RETIRE_DISCARD_BYTES, XBUFFER_USE_CHECK != 0,         \
    XBUFFER_VERSION_MAJOR, XBUFFER_VERSION_MINOR, XBUFFER_VERSION_PATCH,                    \
    XBUFFER_DETAIL_VERSION_PRERELEASE_CODE
#if !XBUFFER_NO_CONFIG_CHECK
#  if defined(_MSC_VER)
#    pragma detect_mismatch("XBUFFER_SCRUB_POPPED", XBUFFER_DETAIL_STR(XBUFFER_SCRUB_POPPED))
#    pragma detect_mismatch("XBUFFER_SCRUB_ERASED", XBUFFER_DETAIL_STR(XBUFFER_SCRUB_ERASED))
#    pragma detect_mismatch("XBUFFER_SCRUB_PADDING", XBUFFER_DETAIL_STR(XBUFFER_SCRUB_PADDING))
#    pragma detect_mismatch("XBUFFER_PIN_QUARANTINE", XBUFFER_DETAIL_STR(XBUFFER_PIN_QUARANTINE))
#    pragma detect_mismatch("XBUFFER_SAVE_SELF_CHECK", XBUFFER_DETAIL_STR(XBUFFER_SAVE_SELF_CHECK))
#    pragma detect_mismatch("XBUFFER_SCRUB_RESET", XBUFFER_DETAIL_STR(XBUFFER_SCRUB_RESET))
#    pragma detect_mismatch("XBUFFER_CHECK_UPLINK", XBUFFER_DETAIL_STR(XBUFFER_CHECK_UPLINK))
#    pragma detect_mismatch("XBUFFER_USE_PMR", XBUFFER_DETAIL_STR(XBUFFER_USE_PMR))
#    pragma detect_mismatch("XBUFFER_NO_EXCEPTIONS", XBUFFER_DETAIL_STR(XBUFFER_NO_EXCEPTIONS))
#    pragma detect_mismatch("XBUFFER_THREAD_CACHES", XBUFFER_DETAIL_STR(XBUFFER_THREAD_CACHES))
#    pragma detect_mismatch("XBUFFER_SLOT_MAX_BYTES", XBUFFER_DETAIL_STR(XBUFFER_SLOT_MAX_BYTES))
#    pragma detect_mismatch("XBUFFER_RELOCATE_STEP_BYTES", XBUFFER_DETAIL_STR(XBUFFER_RELOCATE_STEP_BYTES))
#    pragma detect_mismatch("XBUFFER_SLOT_RETAIN_BYTES", XBUFFER_DETAIL_STR(XBUFFER_SLOT_RETAIN_BYTES))
#    pragma detect_mismatch("XBUFFER_RETIRE_DISCARD_BYTES", XBUFFER_DETAIL_STR(XBUFFER_RETIRE_DISCARD_BYTES))
#    pragma detect_mismatch("XBUFFER_USE_CHECK", XBUFFER_DETAIL_STR(XBUFFER_USE_CHECK))
#    pragma detect_mismatch("XBUFFER_VERSION", XBUFFER_VERSION_STRING)
#  elif defined(__APPLE__) && (defined(__GNUC__) || defined(__clang__))
#    include <cstdio>
#    include <cstdlib>
namespace xbuffer::detail {
template <unsigned long long... Values>
struct [[gnu::visibility("hidden")]] config_tag {
    static constexpr char id = 0;
};
[[gnu::visibility("hidden")]] inline const char* config_first = nullptr;
struct config_check {
    explicit config_check(const char* tag) noexcept {
        if (config_first == nullptr) {
            config_first = tag;
        } else if (config_first != tag) {
            std::fputs("XBuffer configuration mismatch: translation units of this program set the "
                       "XBUFFER_ switches or storage sizes differently, or use different XBuffer "
                       "versions (xbuffer_config.hpp, \"Configuration check\")\n", stderr);
            std::abort();
        }
    }
};
// One per translation unit (internal linkage), run before main.
static const config_check config_check_instance{&config_tag<XBUFFER_DETAIL_CONFIG_VALUES>::id};
} // namespace xbuffer::detail
#  elif defined(__GNUC__) || defined(__clang__)
namespace xbuffer::detail {
template <unsigned long long... Values>
[[gnu::used, gnu::noinline]] inline void config_guard() noexcept {
    __asm__(".globl XBUFFER_CONFIG_MISMATCH__same_XBuffer_version_and_XBUFFER_switches_in_every_translation_unit\n\t"
            ".hidden XBUFFER_CONFIG_MISMATCH__same_XBuffer_version_and_XBUFFER_switches_in_every_translation_unit\n"
            "XBUFFER_CONFIG_MISMATCH__same_XBuffer_version_and_XBUFFER_switches_in_every_translation_unit:");
}
[[gnu::used]] inline void (*const config_guard_instance)() noexcept =
    &config_guard<XBUFFER_DETAIL_CONFIG_VALUES>;
} // namespace xbuffer::detail
#  endif
#endif
