// Settings of the library, and what it expects of the platform.
// docs/rewrite/API.md, "Settings", has the meaning of every switch.
#pragma once

#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>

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
