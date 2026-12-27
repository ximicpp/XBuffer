// The rewrite with the maps of prototype N in the characters of bench/core.
#pragma once
#include "subject_new.hpp"

#include "stable_map.hpp"

#define BENCH_MAP explore::StableMap
#define BENCH_MAP_RECORDS                                          \
    using Items = model::Map<std::uint64_t, model::RichItem>;      \
    using Quests = model::Map<std::uint32_t, model::Quest>;        \
    using FlatItems = model::Map<std::uint64_t, model::Item>;      \
    XBUFFER_RECORD(Items, keys, places, values)                    \
    XBUFFER_RECORD(Quests, keys, places, values)                   \
    XBUFFER_RECORD(FlatItems, keys, places, values)
