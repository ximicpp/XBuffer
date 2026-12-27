// Settings of the library, and what it expects of the platform.
// docs/rewrite/API.md, "Settings", has the meaning of every switch.
#pragma once

#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>   // __GLIBC__

// 1: wrong use is reported where it happens. Without a setting: builds without NDEBUG, and builds with AddressSanitizer.
#ifndef XBUFFER_DEBUG
#if !defined(NDEBUG) || defined(__SANITIZE_ADDRESS__)
#define XBUFFER_DEBUG 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define XBUFFER_DEBUG 1
#endif
#endif
#endif
#ifndef XBUFFER_DEBUG
#define XBUFFER_DEBUG 0
#endif

// Shared libraries that hide their symbols each have their own list of open scopes, so a container grows only in the
// library that opened the edit(). 2 in the library that exports one list for all, 1 in those that use it, 0 otherwise.
#ifndef XBUFFER_SHARED_SCOPES
#define XBUFFER_SHARED_SCOPES 0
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

// Variables that every thread has for itself. In a shared library on glibc this model saves a call at each use; the other
// C libraries do not allow it for a library that is loaded later.
#if defined(__GLIBC__)
#define XBUFFER_THREAD [[gnu::tls_model("initial-exec")]] inline constinit thread_local
#else
#define XBUFFER_THREAD inline constinit thread_local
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
