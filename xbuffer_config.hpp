#pragma once
// Compiler and platform detection, attribute macros and the build switches with their defaults.
#include "xbuffer_version.hpp"

// Big-endian hosts build only with XBUFFER_PORTABLE=1 (contrib/portable/README.md).
#ifndef XBUFFER_PORTABLE
#  define XBUFFER_PORTABLE 0
#endif
// A big-endian host keeps its images in host order; contrib/portable converts at the boundary.
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#  define XBUFFER_DETAIL_BIG_ENDIAN 1
#else
#  define XBUFFER_DETAIL_BIG_ENDIAN 0
#endif

#if defined(_WIN32)
// The lean <windows.h>, without min/max. A client that needs more includes it first.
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

// Off (-fno-exceptions, /EHs-c-): the receive path returns its first failure to the try_*
// entry and any other failure calls the fatal handler.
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

// COLD also tells GCC and Clang that the call is rare.
#if defined(_MSC_VER) && !defined(__clang__)
#define XBUFFER_DETAIL_INLINE __forceinline
#define XBUFFER_DETAIL_NOINLINE __declspec(noinline)
#define XBUFFER_DETAIL_COLD __declspec(noinline)
#define XBUFFER_DETAIL_LAMBDA_INLINE [[msvc::forceinline]]
#elif defined(__GNUC__) || defined(__clang__)
#define XBUFFER_DETAIL_INLINE inline __attribute__((always_inline))
#define XBUFFER_DETAIL_NOINLINE __attribute__((noinline))
#define XBUFFER_DETAIL_COLD __attribute__((noinline, cold))
// Written after a lambda's parameter list.
#define XBUFFER_DETAIL_LAMBDA_INLINE __attribute__((always_inline))
#else
#define XBUFFER_DETAIL_INLINE inline
#define XBUFFER_DETAIL_NOINLINE
#define XBUFFER_DETAIL_COLD
#define XBUFFER_DETAIL_LAMBDA_INLINE
#endif
// A value kept in one register: LLVM otherwise selects the pointer again for each load.
#if defined(__GNUC__) || defined(__clang__)
#define XBUFFER_DETAIL_OPAQUE(value) __asm__("" : "+r"(value))
#else
#define XBUFFER_DETAIL_OPAQUE(value) ((void)0)
#endif

// GCC keeps these out of line below C++26 (push_back +7% instructions).
#if __cplusplus <= 202302L && defined(__GNUC__) && !defined(__clang__)
#define XBUFFER_DETAIL_INLINE_GCC_BELOW_26 XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_GCC_BELOW_26
#endif

// Where only Clang's cost model stops inlining (the flat map and set erase).
#if defined(__clang__)
#define XBUFFER_DETAIL_INLINE_CLANG XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_CLANG inline
#endif

// Where inlining a function makes Clang keep its caller out of line.
#if defined(__clang__)
#define XBUFFER_DETAIL_NOINLINE_CLANG XBUFFER_DETAIL_NOINLINE
#else
#define XBUFFER_DETAIL_NOINLINE_CLANG inline
#endif

// Where inlining a function stops GCC inlining another one; Clang gets slower with it.
#if defined(__GNUC__) && !defined(__clang__)
#define XBUFFER_DETAIL_NOINLINE_GCC XBUFFER_DETAIL_NOINLINE inline
#else
#define XBUFFER_DETAIL_NOINLINE_GCC inline
#endif

// Where only MSVC's cost model stops inlining (flat-map insert and erase helpers).
#if defined(_MSC_VER) && !defined(__clang__)
#define XBUFFER_DETAIL_INLINE_MSVC XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_MSVC inline
#endif

#if XBUFFER_NO_EXCEPTIONS
#define XBUFFER_DETAIL_INLINE_NO_EXCEPTIONS XBUFFER_DETAIL_INLINE
#else
#define XBUFFER_DETAIL_INLINE_NO_EXCEPTIONS inline
#endif

// A prefetch hint for reading (rw 0) or writing (rw 1).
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

#if defined(_MSC_VER) && !defined(__clang__)
#define XBUFFER_DETAIL_ASSUME(x) __assume(x)
#elif defined(__clang__)
#define XBUFFER_DETAIL_ASSUME(x) __builtin_assume(x)
#elif defined(__GNUC__)
// Not [[assume]]: GCC outlines it and passes the object's address, which keeps a proxy in memory.
#define XBUFFER_DETAIL_ASSUME(x) do { if (!(x)) __builtin_unreachable(); } while (0)
#else
#define XBUFFER_DETAIL_ASSUME(x) ((void)0)
#endif

// A loop that usually runs one to three times: no vector code.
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
// For a do-while loop, where GCC 14 warns about the pragma in a template.
#if !defined(XBUFFER_DETAIL_NOVECTOR_DO)
#  if defined(__GNUC__) && !defined(__clang__) && __GNUC__ == 14
#    define XBUFFER_DETAIL_NOVECTOR_DO
#  else
#    define XBUFFER_DETAIL_NOVECTOR_DO XBUFFER_DETAIL_NOVECTOR
#  endif
#endif

// Spares GCC 16 zeroing a variable that is written before it is read.
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(indeterminate)
#define XBUFFER_INDETERMINATE [[indeterminate]]
#endif
#endif
#ifndef XBUFFER_INDETERMINATE
#define XBUFFER_INDETERMINATE
#endif

// ---- Hardening switches (docs/V2_THREAT_MODEL.md, section 4.1) -----------
// OFF by default: they guard only against stale bytes on the wire or a caller's own mistake.
// -DXBUFFER_<NAME>=1, or -DXBUFFER_HARDENED=1 for all of them; the same in every TU.
//   XBUFFER_SCRUB            the four XBUFFER_SCRUB_* below; XBUFFER_CLIENT_VISIBLE types need it.
//   XBUFFER_SCRUB_POPPED     pop_back() zeroes the removed element.
//   XBUFFER_SCRUB_ERASED     clear(), a shrinking resize(), erase and shorter assignments zero
//                            what they vacate.
//   XBUFFER_SCRUB_PADDING    padding inside stored elements is zeroed.
//   XBUFFER_SCRUB_RESET      reset() zeroes the payload it discards.
//   XBUFFER_PIN_QUARANTINE   a block retired inside an edit() / read() scope is not reused before
//                            it closes.
//   XBUFFER_SAVE_SELF_CHECK  save_verified(_into) re-checks the arena header and that the output
//                            does not overlap the source.
//   XBUFFER_CHECK_SORTED     assign_sorted() throws on input that is not strictly ascending (on
//                            without NDEBUG too).
// Not a switch: a retired block is always zeroed, deltas rely on it.
// ON by default: XBUFFER_CHECK_UPLINK, the check of what a client sends. Set it to 0 only when the
// clients are your own code over a protected transport.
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

// On without NDEBUG: the shared publisher's consistency checks, and a cursor used by two applies.
#if !defined(XBUFFER_SYNC_CHECKS)
#  if defined(NDEBUG)
#    define XBUFFER_SYNC_CHECKS 0
#  else
#    define XBUFFER_SYNC_CHECKS 1
#  endif
#endif
// XReceiver: every admit runs the full check instead (a delta has none, apply_delta).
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

// Off where GCC emulates TLS (MinGW, Cygwin): the caches' flags are not reliable at thread exit.
#ifndef XBUFFER_THREAD_CACHES
#  if (defined(__MINGW32__) || defined(__CYGWIN__)) && defined(__GNUC__) && !defined(__clang__)
#    define XBUFFER_THREAD_CACHES 0
#  else
#    define XBUFFER_THREAD_CACHES 1
#  endif
#endif

// ---- Storage sizes (docs/USER_GUIDE.md 3.4) ---------------------------------
#ifndef XBUFFER_SLOT_MAX_BYTES
#  define XBUFFER_SLOT_MAX_BYTES (256u * 1024u)
#endif
// Where a relocating buffer goes when its first reservation is full: 0 is its whole
// maximum, otherwise that many bytes, then doubling (phones and 32-bit hosts).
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
// A retired block of at least this many bytes gives its pages back to the OS instead of
// being cleared (Linux; 0 disables).
#ifndef XBUFFER_RETIRE_DISCARD_BYTES
#  define XBUFFER_RETIRE_DISCARD_BYTES (16u * 1024u)
#endif

namespace xbuffer::detail {
inline constexpr bool scrub_popped = XBUFFER_SCRUB_POPPED != 0;
inline constexpr bool scrub_erased = XBUFFER_SCRUB_ERASED != 0;
inline constexpr bool scrub_reset = XBUFFER_SCRUB_RESET != 0;
inline constexpr bool scrub_padding = XBUFFER_SCRUB_PADDING != 0;
inline constexpr bool pin_quarantine = XBUFFER_PIN_QUARANTINE != 0;
inline constexpr bool save_self_check = XBUFFER_SAVE_SELF_CHECK != 0;
inline constexpr bool check_sorted = XBUFFER_CHECK_SORTED != 0;
} // namespace xbuffer::detail

// ---- Configuration check ------------------------------------------------------
// Every TU must see the same switches, sizes and version; a program whose units disagree is
// refused: a duplicate ELF symbol, LNK2038 with MSVC, or an abort before main on Apple.
// Frozen from 2.0.0, because releases are checked against each other only through them: the ELF
// symbol, the detect_mismatch key "XBUFFER_VERSION" and, on Apple, detail::config_first.
// -DXBUFFER_NO_CONFIG_CHECK=1 leaves the check out.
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
    XBUFFER_CHECK_UPLINK != 0, XBUFFER_NO_EXCEPTIONS != 0,             \
    XBUFFER_THREAD_CACHES != 0, XBUFFER_SLOT_MAX_BYTES, XBUFFER_RELOCATE_STEP_BYTES,         \
    XBUFFER_SLOT_RETAIN_BYTES, XBUFFER_RETIRE_DISCARD_BYTES,                                 \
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
#    pragma detect_mismatch("XBUFFER_NO_EXCEPTIONS", XBUFFER_DETAIL_STR(XBUFFER_NO_EXCEPTIONS))
#    pragma detect_mismatch("XBUFFER_THREAD_CACHES", XBUFFER_DETAIL_STR(XBUFFER_THREAD_CACHES))
#    pragma detect_mismatch("XBUFFER_SLOT_MAX_BYTES", XBUFFER_DETAIL_STR(XBUFFER_SLOT_MAX_BYTES))
#    pragma detect_mismatch("XBUFFER_RELOCATE_STEP_BYTES", XBUFFER_DETAIL_STR(XBUFFER_RELOCATE_STEP_BYTES))
#    pragma detect_mismatch("XBUFFER_SLOT_RETAIN_BYTES", XBUFFER_DETAIL_STR(XBUFFER_SLOT_RETAIN_BYTES))
#    pragma detect_mismatch("XBUFFER_RETIRE_DISCARD_BYTES", XBUFFER_DETAIL_STR(XBUFFER_RETIRE_DISCARD_BYTES))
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
