// The host page before a payload names the buffer that owns it. Allocations find their buffer through it, and it
// follows every move and swap. A record outside the page identifies the buffer for save_verified_into and
// stable_erase_if; it is made on the first request. None of this allocates from the host's heap.
#include <array>
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../xbuffer.hpp"

namespace host {
std::atomic<std::size_t> live{0};
thread_local bool refuse = false;               // the next operator new fails
thread_local bool capture = false;              // keep the address of the next block of this size
thread_local std::size_t capture_size = 0;
thread_local void* watched = nullptr;           // call on_delete when this block is released
thread_local void (*on_delete)() noexcept = nullptr;
}  // namespace host

void* operator new(std::size_t bytes) {
    void* p = std::exchange(host::refuse, false) ? nullptr : std::malloc(bytes ? bytes : 1);
    if (!p) throw std::bad_alloc();
    ++host::live;
    if (host::capture && bytes == host::capture_size) {
        host::watched = p;
        host::capture = false;
    }
    return p;
}
void operator delete(void* p) noexcept {
    if (!p) return;
    const bool call = p == host::watched;
    if (call) host::watched = nullptr;
    --host::live;
    std::free(p);
    if (call) host::on_delete();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

using namespace xbuffer;

struct Owned {
    std::int64_t value{};
    XVector<std::uint32_t> numbers;
};
XBUFFER_RECORD_DERIVED(Owned, (), value, numbers)
XBUFFER_REGISTER_SCHEMA_NAME(Owned, "test.owner.Owned")

namespace {

// Runs f, which must not allocate with operator new.
template <class F>
void without_heap(F&& f) {
    host::refuse = true;
    f();
    assert(std::exchange(host::refuse, false));
}

XUntypedBuffer make(std::int64_t value, std::size_t maximum = 65536) {
    auto buffer = XUntypedBuffer::create<Owned>(4096,
        XUntypedBuffer::maximum_capacity(maximum).with_growth(XGrowPolicy::Automatic));
    buffer.root<Owned>().value = value;
    return buffer;
}

// The page names this buffer, a block goes there and comes back, and its record says that the payload is in use.
// (The record may name an earlier owner: a swap does not write it.)
template <class A>
void check(XUntypedBuffer& buffer, A allocator, std::int64_t value) {
    assert(XBufferCore::owner_from_arena_noexcept(allocator.arena()) == &buffer);
    assert(&XBufferCore::owner_from_arena(allocator.arena()) == &buffer);
    auto* p = allocator.allocate(1);
    *p = ~value;
    assert(*p == ~value && buffer.root<Owned>().value == value);
    allocator.deallocate(p, 1);
    const auto record = buffer.owner_identity();
    assert(record->payload == buffer.data() && record->owner.load());
}
void check(XUntypedBuffer& buffer, std::int64_t value) {
    check(buffer, buffer.allocator<std::int64_t>(), value);
}

template <class F>
bool refused(F&& f) {
    try { f(); } catch (const XBadAlloc&) { return true; }
    return false;
}

void nothing_on_the_heap() {
    { auto warm = make(0); (void)warm.owner_identity(); }   // what a thread sets up once
    auto buffer = make(1);
    check(buffer, 1);
    const auto bytes = buffer.copy_bytes();
    without_heap([&] {
        for (int i = 0; i < 1000; ++i) check(buffer, 1);
        for (int i = 0; i < 100; ++i) {
            auto other = make(i);
            check(other, i);
        }
    });
    assert(buffer.copy_bytes() == bytes);
    const auto live = host::live.load();
    for (int i = 0; i < 500; ++i) {
        auto other = make(i);
        std::string wire;
        other.save_verified_into<Owned>(wire);
    }
    assert(host::live.load() == live);

    // A longer slot is another place: the old record is released, a new one is made on request.
    auto moving = XUntypedBuffer::create<Owned>(1024);
    if (moving.storage_kind() != XStorageKind::MovableSlot) return;
    { XUntypedBuffer warm(moving.accessible_bytes() * 2); }
    const auto record = moving.owner_identity();
    const auto* before = moving.get_address();
    without_heap([&] { assert(moving.grow(moving.accessible_bytes())); });
    assert(moving.get_address() != before && record->owner.load() == nullptr);
    check(moving, 0);
}

// Creating, loading and moving make no record. When it cannot be made, the buffers stay as they are.
void record_fails() {
    auto kept = make(42);
    const auto* base = kept.get_address();
    const auto wire = kept.save_verified<Owned>();
    const auto bytes = kept.copy_bytes();
    detail::fail_next_registry_registration();
    auto made = make(7);
    auto loaded = XUntypedBuffer::load_verified<Owned>(wire);
    auto moved = std::move(made);
    moved.swap(loaded);
    assert(detail::pending_registry_failure);
    assert(refused([&] { (void)moved.owner_identity(); }) && !detail::pending_registry_failure);
    detail::fail_next_registry_registration();
    assert(refused([&] {
        (void)loaded.owner_identity();
        kept = std::move(loaded);
    }));
    assert(kept.get_address() == base && kept.copy_bytes() == bytes);
    check(kept, 42);
    check(moved, 42);   // the second request succeeds
    check(loaded, 7);
}

void moves_and_swaps() {
    auto first = make(11), second = make(22);
    const auto a = first.allocator<std::int64_t>(), b = second.allocator<std::int64_t>();
    const auto* base = first.get_address();
    without_heap([&] {
        XUntypedBuffer moved(std::move(first));
        check(moved, a, 11);
        assert(first.get_address() == nullptr && first.get_size() == 0);
        moved.swap(second);
        check(second, a, 11);
        check(moved, b, 22);
        static_cast<XBufferCore&>(moved) = std::move(static_cast<XBufferCore&>(second));
        check(moved, a, 11);
        first = std::move(moved);
        first.swap(first);
        auto& self = first;
        first = std::move(self);
        check(first, a, 11);
    });
    assert(first.get_address() == base);

    // std::swap is three moves, and leaves the same as the member.
    auto load = [](std::int64_t value) {
        return XUntypedBuffer::load_verified<Owned>(make(value).save_verified<Owned>(),
            XUntypedBuffer::maximum_capacity(65536).with_growth(XGrowPolicy::Automatic));
    };
    auto c = load(31), d = load(32), e = load(31), f = load(32);
    const auto in_c = c.allocator<std::int64_t>(), in_d = d.allocator<std::int64_t>();
    const auto epoch_c = c.epoch(), epoch_d = d.epoch();
    without_heap([&] { std::swap(c, d); e.swap(f); });
    assert(c.epoch() == epoch_c + 2 && d.epoch() == epoch_d + 2);
    assert(c.copy_bytes() == e.copy_bytes() && d.copy_bytes() == f.copy_bytes());
    assert(c.growth_policy() == e.growth_policy() && c.storage_kind() == e.storage_kind());
    check(c, in_d, 32);
    check(d, in_c, 31);

    // The policy goes with the content, and a buffer that was moved from has the default one.
    XUntypedBuffer target;
    target.set_growth_policy(XGrowPolicy::Automatic);
    c.set_growth_policy(XGrowPolicy::Explicit);
    target = std::move(c);
    assert(target.growth_policy() == XGrowPolicy::Explicit && c.growth_policy() == XGrowPolicy::InPlace);
    XUntypedBuffer empty;
    empty.set_growth_policy(XGrowPolicy::Automatic);
    XUntypedBuffer from_empty(std::move(empty));
    assert(from_empty.growth_policy() == XGrowPolicy::Automatic && empty.growth_policy() == XGrowPolicy::InPlace);
    c = make(41);
    check(c, 41);
    check(target, 32);
}

// A maximum of 4 MiB reserves a little more, so the pool may keep more.
constexpr std::size_t pooled_maximum = 4u << 20;
XBufferPool one_mapping() { return XBufferPool({1, 2 * pooled_maximum, 2 * pooled_maximum}); }

void reused_addresses() {
    std::vector<XUntypedBuffer> many;
    for (int i = 0; i < 1000; ++i) many.push_back(make(i));   // (and the vector moves them)
    for (int i = 0; i < 1000; ++i) check(many[i * 593 % 1000], i * 593 % 1000);
    many.clear();
    auto pool = one_mapping();
    const auto pooled = XUntypedBuffer::maximum_capacity(pooled_maximum).with_storage(XStorage::Pinned).with_pool(pool);
    auto buffer = XUntypedBuffer::create<Owned>(4096, pooled);
    auto* base = buffer.data();
    check(buffer, 0);
    buffer = XUntypedBuffer{};
    assert(XBufferCore::owner_from_arena_noexcept(base) == nullptr);
    buffer = XUntypedBuffer::create<Owned>(4096, pooled);
    assert(buffer.data() == base);
    check(buffer, 0);
}

// The last handle of a pool goes with the buffer that a move replaces. By then the move is complete.
XUntypedBuffer* replaced = nullptr;
bool move_was_complete = false;
void replace_a_pooled_buffer() {
    auto from = make(419);
    XUntypedBuffer to;
    host::capture_size = sizeof(detail::VirtualMemoryStorage);
    host::capture = true;
    {
        auto pool = one_mapping();
        to = XUntypedBuffer::create<Owned>(4096, XUntypedBuffer::maximum_capacity(pooled_maximum).with_pool(pool));
    }
    assert(!host::capture && host::watched);
    replaced = &to;
    host::on_delete = [] () noexcept { check(*replaced, 419); move_was_complete = true; };
    to = std::move(from);
    assert(move_was_complete);
}

void threads() {
    std::vector<std::thread> workers;
    for (int id = 0; id < 8; ++id) {
        workers.emplace_back([id] {
            detail::fail_next_registry_registration();   // of this thread only
            assert(refused([] { (void)make(0).owner_identity(); }));
            for (int i = 0; i < 100; ++i) {
                auto a = make(id * 1000 + i), b = make(-1);
                const auto allocator = a.allocator<std::int64_t>();
                a.swap(b);
                check(b, allocator, id * 1000 + i);
                check(a, -1);
            }
        });
    }
    for (auto& worker : workers) worker.join();
}

// A global buffer is still usable after the thread-local objects of the main thread are gone.
XUntypedBuffer global;
struct AtExit {
    ~AtExit() {
        check(global, 617);
        auto loaded = XUntypedBuffer::load_verified<Owned>(global.save_verified<Owned>());
        check(loaded, 617);
    }
};
}  // namespace

int main() {
    nothing_on_the_heap();
    record_fails();
    moves_and_swaps();
    reused_addresses();
    replace_a_pooled_buffer();
    threads();
    global = make(617);
    static AtExit at_exit;
}
