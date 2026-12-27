// Type evolution: a later version of a record takes new fields from the XSpare of the version before. Both versions have
// one fingerprint and read each other's messages; there is no conversion step.
// docs/rewrite/API.md, "Evolution", has the rules that the compiler checks.
#pragma once

#include <xbuffer/type.hpp>

// NEW is the version after OLD; both have their XBUFFER_RECORD line above. Every version names only the one before it. In
// NEW a field that OLD does not have reads as 0 when the message comes from an old program.
#define XBUFFER_EVOLVES(NEW, OLD)                                                                   \
    template <>                                                                                     \
    struct xbuffer::image::EvolvesFrom<NEW> {                                                       \
        static_assert(sizeof(NEW) == sizeof(OLD) && alignof(NEW) == alignof(OLD),                   \
                      "XBUFFER_EVOLVES: the new version has the size and alignment of the old one"); \
        using type = OLD;                                                                           \
    };
