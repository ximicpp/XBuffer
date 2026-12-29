// A buffer that a C++ program and C# in the same process change in turn, in the same memory: XShared<T> owns it in C++, and
// XBuffer<T>.Attach(handle) reaches it in C#. docs/CSHARP.md, "Share a buffer with C++", has the rules.
#pragma once

#include <xbuffer/image.hpp>
#include <xbuffer/version.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>

namespace xbuffer {
namespace image {

// The two sides are two libraries, which take each other's Buffer and Scope as they are. So both have to come from one release;
// with AddressSanitizer a Scope is larger.
constexpr std::uint64_t SHARED_LAYOUT = std::uint64_t{0xb0ffe5} << 40 |
    std::uint64_t{XBUFFER_VERSION_MAJOR << 16 | XBUFFER_VERSION_MINOR << 8 | XBUFFER_VERSION_PATCH} << 16 | sizeof(Scope);

// What they know of each other. It stays where it is until the buffer goes.
struct Shared {
    std::uint64_t layout = SHARED_LAYOUT;   // read before anything else
    Buffer* buffer = nullptr;
    Scope** at_work = nullptr;   // the open scopes of the side that changes the buffer now, in the thread that does it
    bool guest_at_work = false;  // which side that is. If they are one library their lists are one too
    // The side that attached to the buffer, and what it wants to know: before the owner changes something or could, after
    // that, and before the buffer goes.
    void* guest = nullptr;
    void (*enters)(void* guest) noexcept = nullptr;
    void (*leaves)(void* guest) noexcept = nullptr;
    void (*ends)(void* guest) noexcept = nullptr;
};

XBUFFER_INLINE bool is_listed(const Scope* first, const Scope* scope) noexcept {
    while (first != nullptr && first != scope) {
        first = first->outer;
    }
    return first != nullptr;
}

// One side is at work in the buffer. Each library has a list of its own of the scopes that are open in a thread; meanwhile
// those of the other side are in the list of this one too. So a change inside a change of the other side is a part of it, a
// container finds its scope, and what needs a closed buffer returns `busy`.
class Visit {
public:
    Visit() noexcept {}
    XBUFFER_INLINE void begin(Shared& shared, bool by_guest) noexcept {
        mBefore = shared.at_work;
        mGuestBefore = shared.guest_at_work;
        shared.at_work = &current_scope();
        shared.guest_at_work = by_guest;
        mLast = nullptr;
        if (mBefore != nullptr && *mBefore != nullptr && mBefore != shared.at_work) [[unlikely]] {
            join_lists(*mBefore);
        }
    }
    XBUFFER_INLINE void end(Shared& shared) noexcept {
        if (mLast != nullptr) [[unlikely]] {
            part_lists();
        }
        shared.at_work = mBefore;
        shared.guest_at_work = mGuestBefore;
    }

private:
    // Theirs goes in front of ours, up to the scope from which on both are the same: this side can have been at work before
    // the other one.
    XBUFFER_NOINLINE void join_lists(Scope* theirs) noexcept {
        mTheirs = theirs;
        mOurs = current_scope();
        for (Scope* scope = theirs; scope != nullptr && !is_listed(mOurs, scope); scope = scope->outer) {
            mLast = scope;
        }
        if (mLast != nullptr) {
            mAfter = std::exchange(mLast->outer, mOurs);
            current_scope() = theirs;
        }
    }
    // Scopes that came meanwhile and are still open stay in our list: the core hears late of some edits of C#.
    XBUFFER_NOINLINE void part_lists() noexcept {
        Scope** link = &current_scope();
        while (*link != mTheirs) {
            if (*link == nullptr) {
                fail("a shared buffer is changed by two threads at once");
            }
            link = &(*link)->outer;
        }
        *link = mOurs;
        mLast->outer = mAfter;
    }

    Scope** mBefore;
    bool mGuestBefore;
    Scope* mLast;    // of theirs that was not in our list. Null: there was none, and the others have no value
    Scope* mTheirs;
    Scope* mOurs;
    Scope* mAfter;   // what came after mLast
};

// The owner of the buffer is at work in it.
class OwnerVisit {
public:
    XBUFFER_INLINE explicit OwnerVisit(Shared& shared) noexcept : mShared(shared) {
        if (shared.guest != nullptr) {
            shared.enters(shared.guest);
        }
        mVisit.begin(shared, false);
    }
    OwnerVisit(const OwnerVisit&) = delete;
    OwnerVisit& operator=(const OwnerVisit&) = delete;
    XBUFFER_INLINE ~OwnerVisit() {
        mVisit.end(mShared);
        if (mShared.guest != nullptr) {   // it can have come or gone meanwhile
            mShared.leaves(mShared.guest);
        }
    }

private:
    Shared& mShared;
    Visit mVisit;
};

}  // namespace image

// Stays where it is, because C# knows its address: a program that needs many puts them into a node-based container or behind
// a std::unique_ptr. One thread at a time works with it, in C++ and C# together; while nobody changes it, any number may read.
template <class T>
class XShared {
public:
    XShared() noexcept : XShared(image::MAX_USED) {}
    explicit XShared(std::size_t limit) noexcept : mBuffer(limit) { mShared.buffer = &image::buffer_of(mBuffer); }
    XShared(const XShared&) = delete;
    XShared& operator=(const XShared&) = delete;
    // Views in C# throw from now on.
    ~XShared() {
        if (mShared.guest == nullptr) {
            return;
        }
        {
            const image::OwnerVisit visit(mShared);
            if (image::is_open(*mShared.buffer)) {
                image::fail("a shared buffer is destroyed inside an Edit of C#");
            }
        }
        mShared.ends(mShared.guest);
    }

    // As XBuffer::edit(). Inside an Edit of C# it is a part of that one.
    template <class F>
    XStatus edit(F&& f) {
        const image::OwnerVisit visit(mShared);
        return mBuffer.edit(std::forward<F>(f));
    }
    // As XBuffer::read().
    template <class F>
    auto read(F&& f) const {
        return mBuffer.read(std::forward<F>(f));
    }
    // Calls f(XBuffer<T>&) and returns its result: for all else that a program does with a buffer, such as load(), pack(),
    // borrow(), transact() and deltas. The reference is for this call only: C# would not notice a later change through it.
    template <class F>
    auto use(F&& f) {
        const image::OwnerVisit visit(mShared);
        return std::invoke(std::forward<F>(f), mBuffer);
    }

    // For XBuffer<T>.Attach() in C#. Valid as long as this object.
    void* handle() noexcept { return &mShared; }

private:
    XBuffer<T> mBuffer;
    image::Shared mShared;
};

}  // namespace xbuffer
