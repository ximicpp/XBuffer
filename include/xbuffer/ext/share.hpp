// One message that C++ and C# or Python change in the same memory, in one process.
//
//     XShared<World> world;                                             // C++ owns the message
//     extern "C" void* game_world() { return world.address(); }         // C#: XBuffer<World>.Attach(game_world())
//     (*world)->tick += 1;
//
// The other way round XBuffer<T>::from() reaches a message that C# owns.
//
// Both sides use the same object: there is no copy, nothing to synchronize, and no call that says who is at work. One thread at a
// time changes the message, C++ and C# together; if the threads differ, a lock or a queue between them hands it over. One side
// can call the other in the middle of a change: what C++ does there ends views of C# exactly when it would end references of
// C++, see buffer.hpp. Both sides have to come from one version of XBuffer; compilers and settings can differ, but
// AddressSanitizer has to be in both or in none.
#pragma once

#include <xbuffer/buffer.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/space.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <thread>
#include <type_traits>

namespace xbuffer {
namespace image {

// The memory of a control block that other languages know the address of. It is never given back to the system: a view of C#
// that outlives its message still finds a control block there, with another stamp, and throws. When the message is given back
// and nobody is attached any more, the next message can have it.
struct SharedSpace {
    Space space;                        // first, because its address is the one that the others have
    std::atomic<std::uint32_t> users;   // the owner, and one for each that has attached
    void* checks;                       // these two are of the native library of C#, see xbuffer_core.cpp. Null in a new one
    void* transaction;
    SharedSpace* next;                  // among those that nobody uses
};
static_assert(std::is_standard_layout_v<SharedSpace> && offsetof(SharedSpace, space) == 0);

// Not a std::mutex: a buffer that is a global variable can go after a mutex has. It is held for a few instructions.
class UnusedSpaces {
public:
    SharedSpace* take() noexcept {
        lock();
        SharedSpace* const first = mFirst;
        if (first != nullptr) {
            mFirst = first->next;
        }
        mLocked.store(false, std::memory_order_release);
        return first;
    }
    void add(SharedSpace& shared) noexcept {
        lock();
        shared.next = mFirst;
        mFirst = &shared;
        mLocked.store(false, std::memory_order_release);
    }

private:
    void lock() noexcept {
        while (mLocked.exchange(true, std::memory_order_acquire)) {
            std::this_thread::yield();
        }
    }

    std::atomic<bool> mLocked{false};
    SharedSpace* mFirst = nullptr;
};
inline constinit UnusedSpaces unused_spaces;

constexpr Stamp stamp_after(Stamp stamp) noexcept {
    const std::uint32_t next = static_cast<std::uint32_t>(stamp) + 1;
    return static_cast<Stamp>(next != 0 ? next : 1);   // no view has the stamp 0
}

// An empty buffer. Null without memory.
inline SharedSpace* new_shared(const Table& table, std::size_t limit) noexcept {
    SharedSpace* shared = unused_spaces.take();
    if (shared == nullptr) {
        void* const memory = std::calloc(1, sizeof(SharedSpace));
        if (memory == nullptr) {
            return nullptr;
        }
        shared = new (memory) SharedSpace{};
    }
    const Stamp last = shared->space.current;
    set_up(shared->space, table, limit);
    shared->space.drops = nullptr;   // C# drops nothing without telling the message
    shared->space.current = stamp_after(last);
    shared->space.stamp = shared->space.current;
    shared->checks = nullptr;
    shared->transaction = nullptr;
    shared->users.store(1, std::memory_order_relaxed);
    return shared;
}

// One user less.
inline void leave(SharedSpace& shared) noexcept {
    if (shared.users.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        unused_spaces.add(shared);
    }
}

// By the owner. Whoever is still attached finds an empty control block that nobody can come into.
inline void give_back(SharedSpace& shared) noexcept {
    const Stamp last = shared.space.current;
    const std::uint64_t version = shared.space.version;
    tear_down(shared.space);
    shared.space = Space{};
    shared.space.version = version;
    shared.space.current = stamp_after(last);
    shared.space.stamp = shared.space.current;
    set_enter(shared.space, GONE);
    leave(shared);
}

}  // namespace image

// An XBuffer<T> that C# and Python can reach. It cannot be moved: they know its address.
template <class T>
class XShared {
public:
    XShared() : XShared(image::MAX_USED) {}
    explicit XShared(std::size_t limit) : mShared(image::new_shared(image::MessageLayout<T>::TABLE, limit)) {
        if (mShared == nullptr) {
            image::fail("no memory for a shared buffer");
        }
        image::expect_drops(mShared->space);
    }
    XShared(const XShared&) = delete;
    XShared& operator=(const XShared&) = delete;
    // Views and attached buffers in C# throw from now on.
    ~XShared() { image::give_back(*mShared); }

    XBuffer<T>& operator*() noexcept { return *reinterpret_cast<XBuffer<T>*>(&mShared->space); }
    XBuffer<T>* operator->() noexcept { return &**this; }
    const XBuffer<T>& operator*() const noexcept { return *reinterpret_cast<const XBuffer<T>*>(&mShared->space); }
    const XBuffer<T>* operator->() const noexcept { return &**this; }

    // For XBuffer<T>.Attach() in C# and attach() in Python. Valid as long as this object.
    void* address() const noexcept { return mShared; }

private:
    image::SharedSpace* const mShared;
};

}  // namespace xbuffer
