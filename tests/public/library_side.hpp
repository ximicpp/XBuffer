// What a shared library of test_libraries.cpp does with buffers. The program and two libraries, all with hidden symbols, have
// the same functions, so each has its own copy of everything that XBuffer keeps for the process or for a thread.
#pragma once

#include "game.hpp"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>

namespace side {

using Message = game::Unit<game::Lib>;
using Buffer = lib::XBuffer<Message>;

struct Functions {
    Buffer* (*create)();
    void (*destroy)(Buffer*);
    bool (*change)(Buffer&, std::uint32_t items);           // an edit() that needs memory
    void (*grow)(Message&, std::uint32_t items);            // inside an edit() that is open already
    bool (*load)(Buffer&, const std::string& message);
    bool (*borrow)(Buffer&);
    void (*move)(Buffer& from, Buffer& to);
    void (*set_heap)(bool empty);                           // of this library only
};

template <class U>
void fill(U& u, std::uint32_t items) {
    u.level += 1;
    u.items.clear();
    for (std::uint32_t i = 0; i != items; ++i) {
        auto& item = u.items.emplace_back();
        item.id = i;
        item.name = "item number " + std::to_string(i);
        u.notes[item.name] += 1;
    }
}

inline bool gEmptyHeap = false;

#if TEST_HEAP
// The memory of each library knows its owner, and the others must not release it.
inline const int OWNER = 0;  // its address is another one in every library
struct Owned {
    const int* owner;
    std::size_t unused;
};
#endif

inline Functions functions() {
    return {
        [] { return new Buffer; },
        [](Buffer* buffer) { delete buffer; },
        [](Buffer& buffer, std::uint32_t items) { return bool(buffer.edit([&](Message& unit) { fill(unit, items); })); },
        [](Message& unit, std::uint32_t items) { fill(unit, items); },
        [](Buffer& buffer, const std::string& message) {
            return bool(lib::XReceiver<lib::XLink::untrusted>(std::size_t{1} << 26).load(buffer, message));
        },
        [](Buffer& buffer) { return bool(buffer.borrow()); },
        [](Buffer& from, Buffer& to) { to = std::move(from); },
        [](bool empty) { gEmptyHeap = empty; },
    };
}

}  // namespace side

#ifdef _WIN32
#define SIDE_EXPORT extern "C" __declspec(dllexport)
#else
#define SIDE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

#if TEST_HEAP
extern "C" {
void* __real_malloc(std::size_t);
void* __real_realloc(void*, std::size_t);
void __real_free(void*);

__attribute__((visibility("hidden"))) void* __wrap_malloc(std::size_t bytes) {
    auto* const memory = side::gEmptyHeap ? nullptr : static_cast<side::Owned*>(__real_malloc(sizeof(side::Owned) + bytes));
    if (memory == nullptr) {
        return nullptr;
    }
    memory->owner = &side::OWNER;
    return memory + 1;
}
__attribute__((visibility("hidden"))) void* __wrap_realloc(void* old, std::size_t bytes) {
    auto* const before = static_cast<side::Owned*>(old) - 1;
    if (before->owner != &side::OWNER) {
        std::fputs("test_libraries: memory of another library is changed\n", stderr);
        std::abort();
    }
    auto* const memory = side::gEmptyHeap ? nullptr
                                          : static_cast<side::Owned*>(__real_realloc(before, sizeof(side::Owned) + bytes));
    return memory == nullptr ? nullptr : memory + 1;
}
__attribute__((visibility("hidden"))) void __wrap_free(void* old) {
    if (old == nullptr) {
        return;
    }
    auto* const memory = static_cast<side::Owned*>(old) - 1;
    if (memory->owner != &side::OWNER) {
        std::fputs("test_libraries: memory of another library is released\n", stderr);
        std::abort();
    }
    __real_free(memory);
}
}
#endif
