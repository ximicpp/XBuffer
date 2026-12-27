// The rewrite with the maps of prototype I in the characters of bench/core.
#pragma once
#include "subject_new.hpp"

#include "indexed_map.hpp"

#define BENCH_MAP explore::IndexedMap
#define BENCH_MAP_RECORDS                                          \
    using Items = model::Map<std::uint64_t, model::RichItem>;      \
    using Quests = model::Map<std::uint32_t, model::Quest>;        \
    using FlatItems = model::Map<std::uint64_t, model::Item>;      \
    XBUFFER_RECORD(Items::Entry, first, second)                    \
    XBUFFER_RECORD(Quests::Entry, first, second)                   \
    XBUFFER_RECORD(FlatItems::Entry, first, second)                \
    XBUFFER_RECORD(Items, places, entries)                         \
    XBUFFER_RECORD(Quests, places, entries)                        \
    XBUFFER_RECORD(FlatItems, places, entries)
