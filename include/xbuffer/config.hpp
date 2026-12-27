// Settings of the library, and what it expects of the platform.
// docs/rewrite/API.md, "Settings", has the meaning of every switch.
#pragma once

#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>   // __GLIBC__

#if defined(__SANITIZE_ADDRESS__)
#define XBUFFER_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define XBUFFER_ASAN 1
#endif
#endif
#ifndef XBUFFER_ASAN
#define XBUFFER_ASAN 0
#endif

// 1: wrong use is reported where it happens. Without a setting: builds without NDEBUG, and builds with AddressSanitizer.
#ifndef XBUFFER_DEBUG
#if !defined(NDEBUG) || XBUFFER_ASAN
#define XBUFFER_DEBUG 1
#else
#define XBUFFER_DEBUG 0
#endif
#endif
// Then AddressSanitizer also finds references that a change has ended: what they lead to is not used again for a while.
#if XBUFFER_ASAN && XBUFFER_DEBUG
#define XBUFFER_POISON 1
#include <sanitizer/asan_interface.h>
#else
#define XBUFFER_POISON 0
#endif

// Shared libraries that hide their symbols each have their own list of open scopes, so a container grows only in the
// library that opened the edit(). 2 in the library that exports one list for all, 1 in those that use it, 0 otherwise.
#ifndef XBUFFER_SHARED_SCOPES
#define XBUFFER_SHARED_SCOPES 0
#endif
#if !defined(_WIN32)
#define XBUFFER_SCOPES_API [[gnu::visibility("default")]]
#elif XBUFFER_SHARED_SCOPES == 2
#define XBUFFER_SCOPES_API __declspec(dllexport)
#else
#define XBUFFER_SCOPES_API __declspec(dllimport)
#endif

// Functions of a few instructions on the paths that a program calls all the time, and functions that are rarely called.
#if defined(__GNUC__) || defined(__clang__)
#define XBUFFER_INLINE [[gnu::always_inline]] inline
#define XBUFFER_NOINLINE [[gnu::noinline]] inline
#define XBUFFER_COLD [[gnu::noinline, gnu::cold]] inline
#elif defined(_MSC_VER)
#define XBUFFER_INLINE __forceinline
#define XBUFFER_NOINLINE __declspec(noinline) inline
#define XBUFFER_COLD __declspec(noinline) inline
#else
#define XBUFFER_INLINE inline
#define XBUFFER_NOINLINE inline
#define XBUFFER_COLD inline
#endif

// For the first branch of an `if` whose condition stays the same for a whole loop: the compiler makes two loops of it, with
// constant steps. Clang would choose one of two steps without a branch, and so have one slower loop with the step in a register.
#if defined(__clang__)
#define XBUFFER_SAME_IN_LOOP [[unlikely]]
#else
#define XBUFFER_SAME_IN_LOOP
#endif

// Starts to load the cache line at an address, which can be any.
#if defined(__GNUC__) || defined(__clang__)
#define XBUFFER_PREFETCH(ADDRESS) __builtin_prefetch(ADDRESS)
#else
#define XBUFFER_PREFETCH(ADDRESS) static_cast<void>(ADDRESS)
#endif

// Variables that every thread has for itself. In a shared library on glibc this model saves a call at each use; the other
// C libraries do not allow it for a library that is loaded later.
#if defined(__GLIBC__)
#define XBUFFER_THREAD [[gnu::tls_model("initial-exec")]] inline constinit thread_local
#else
#define XBUFFER_THREAD inline constinit thread_local
#endif

// Files that were compiled with different values do not link: LNK2038, or a symbol that is there twice. Apple's linker does not
// notice it.
#if defined(_MSC_VER)
#define XBUFFER_AS_TEXT(X) #X
#define XBUFFER_VALUE(X) XBUFFER_AS_TEXT(X)
#pragma detect_mismatch("XBUFFER_DEBUG", XBUFFER_VALUE(XBUFFER_DEBUG))
#pragma detect_mismatch("XBUFFER_POISON", XBUFFER_VALUE(XBUFFER_POISON))
#pragma detect_mismatch("XBUFFER_SHARED_SCOPES", XBUFFER_VALUE(XBUFFER_SHARED_SCOPES))
#elif defined(__ELF__)
namespace xbuffer::image {
template <int DEBUG, int POISON, int SHARED_SCOPES>
[[gnu::used, gnu::noinline]] inline void settings() noexcept {
    __asm__(".globl XBUFFER_settings_differ_between_files\n.hidden XBUFFER_settings_differ_between_files\n"
            "XBUFFER_settings_differ_between_files:");
}
[[gnu::used]] inline void (*const same_settings)() noexcept = &settings<XBUFFER_DEBUG, XBUFFER_POISON, XBUFFER_SHARED_SCOPES>;
}  // namespace xbuffer::image
#endif

namespace xbuffer::image {

struct AlignmentProbe {
    char first;
    std::int64_t second;
};

static_assert(CHAR_BIT == 8);
static_assert(sizeof(void*) == 4 || sizeof(void*) == 8, "XBuffer runs on 32-bit and 64-bit platforms");
static_assert(offsetof(AlignmentProbe, second) == 8 && alignof(double) == 8,
              "XBuffer: 64-bit integers and double must be aligned to 8 bytes in a record. "
              "32-bit x86 on Linux needs -malign-double");
#ifndef XBUFFER_BIG_ENDIAN
static_assert(std::endian::native == std::endian::little,
              "XBuffer: a big-endian host needs the target XBuffer::big_endian (xbuffer/ext/big_endian.hpp)");
#endif

}  // namespace xbuffer::image
