// R1 slot storage: the storage rule, movable grow(), reload onto slots,
// owners without storage, zeroing of reused slots, wire
// equality with VM storage, failure atomicity and cross-thread release;
// trimmed slots of a page or more keep no page, header included; free slots
// keep no more pages than the retention budget.
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "../xbuffer.hpp"
#if defined(__linux__)
#  include <sys/mman.h>
#  include <unistd.h>
#endif
#include "raw_root.hpp"   // load_raw, raw_root (tests/support)
#include "xbuffer_compactor.hpp"   // the tests' oracle (tests/support)
using namespace xbuffer;

struct SlotRoot {
    std::uint64_t id{};
    XString name;
    XVector<std::uint32_t> values;
    XVector<XString> labels;
};
XBUFFER_RECORD_DERIVED(SlotRoot, (), id, name, values, labels)
XBUFFER_REGISTER_SCHEMA_NAME(SlotRoot, "test.SlotRoot")

namespace {
void need(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }

constexpr auto kDefault = XBufferCore::DEFAULT_MAXIMUM_CAPACITY;
constexpr auto kSlotMax = XBufferCore::SLOT_MAX;

XBufferCore::MaximumCapacity pinned(std::size_t bytes = kDefault) {
    return XUntypedBuffer::maximum_capacity(bytes).with_storage(XStorage::Pinned);
}

template <class F>
bool throws_invalid(F&& f) {
    try { f(); } catch (const std::invalid_argument&) { return true; }
    return false;
}

// The same mutation sequence for every storage: allocations, a freed block
// (a hole), string growth and a vector that outgrows its first block.
void fill(XUntypedBuffer& b, std::uint64_t id, std::size_t n) {
    auto& r = b.root<SlotRoot>();
    r.id = id;
    r.name = "slot-" + std::to_string(id) + std::string(48, 'n');
    auto* hole = b.arena()->allocate_aligned(120, 8);
    std::memset(hole, 0xcd, 120);
    b.arena()->deallocate(hole, 120);
    for (std::size_t i = 0; i < n; ++i) r.values.push_back(std::uint32_t(id * 7 + i));
    for (std::size_t i = 0; i < 4; ++i) r.labels.emplace_back() = "label-" + std::to_string(i) + std::string(i * 9, 'l');
}

void check(XUntypedBuffer& b, std::uint64_t id, std::size_t n) {
    auto& r = b.root<SlotRoot>();
    need(r.id == id, "id");
    need(r.name == "slot-" + std::to_string(id) + std::string(48, 'n'), "name");
    need(r.values.size() == n, "values size");
    for (std::size_t i = 0; i < n; ++i) need(r.values[i] == std::uint32_t(id * 7 + i), "values");
    need(r.labels.size() >= 4 && r.labels[3] == "label-3" + std::string(27, 'l'), "labels");
}

// Grows an Explicit buffer by hand until `n` values fit.
void fill_explicit(XUntypedBuffer& b, std::uint64_t id, std::size_t n) {
    for (;;) {
        try {
            fill(b, id, n);
            return;
        } catch (const XBadAlloc&) {
            // Start over on a reset root: partial content is not reused.
            const auto size = b.get_size();
            need(b.grow(size), "explicit grow");
            (void)b.reset<SlotRoot>();
        }
    }
}

void storage_rule() {
    XUntypedBuffer by_size(4096);
    need(by_size.storage_kind() == XStorageKind::MovableSlot && !by_size.address_stable(), "default -> movable slot");
    need(by_size.maximum_capacity() == kDefault, "default maximum");
    need(by_size.reserved_bytes() == 8192 && by_size.accessible_bytes() == 8192 - 64, "8 KiB class");
    need(reinterpret_cast<std::uintptr_t>(by_size.get_address()) % 64 == 0, "payload 64-aligned");

    auto created = XUntypedBuffer::create<SlotRoot>(4096, XUntypedBuffer::maximum_capacity(8 * 1024 * 1024));
    need(created.storage_kind() == XStorageKind::MovableSlot, "README create -> movable slot");

    for (auto growth : {XGrowPolicy::Explicit, XGrowPolicy::Automatic}) {
        XUntypedBuffer small(4096, XUntypedBuffer::maximum_capacity(64 * 1024).with_growth(growth));
        need(small.storage_kind() == XStorageKind::PinnedSlot && small.address_stable(), "small maximum -> pinned slot");
        // 64 KiB + the header needs the 128 KiB class.
        need(small.reserved_bytes() == 128 * 1024, "pinned slot holds the maximum");
        XUntypedBuffer at_max(4096, XUntypedBuffer::maximum_capacity(kSlotMax).with_growth(growth));
        need(at_max.storage_kind() == XStorageKind::PinnedSlot, "SLOT_MAX -> pinned slot");
    }

    // The default growth: a slot by content, whatever the maximum.
    XUntypedBuffer small_limit(4096, XUntypedBuffer::maximum_capacity(64 * 1024));
    need(small_limit.storage_kind() == XStorageKind::MovableSlot && small_limit.reserved_bytes() == 8192,
         "small maximum, default growth -> movable slot");

    XUntypedBuffer automatic(4096, XUntypedBuffer::maximum_capacity(256 * 1024 * 1024).with_growth(XGrowPolicy::Automatic));
    need(automatic.storage_kind() == XStorageKind::Vm, "Automatic, large maximum -> VM");
    XUntypedBuffer large_initial(kSlotMax + 1);
    need(large_initial.storage_kind() == XStorageKind::Vm, "initial > SLOT_MAX -> VM");
    XBufferPool pool(XBufferPool::Limits{2, 1u << 26, 1u << 26});
    XUntypedBuffer pooled(4096, XUntypedBuffer::maximum_capacity(1024 * 1024).with_pool(pool));
    need(pooled.storage_kind() == XStorageKind::Vm, "pool -> VM");
    XUntypedBuffer pinned_small(4096, pinned(64 * 1024));
    need(pinned_small.storage_kind() == XStorageKind::Vm, "Pinned -> VM");

    const auto movable = XUntypedBuffer::maximum_capacity(kDefault).with_storage(XStorage::Movable);
    XUntypedBuffer explicit_movable(4096, movable);
    need(explicit_movable.storage_kind() == XStorageKind::MovableSlot, "Movable request");
    need(throws_invalid([&] { XUntypedBuffer b(4096, movable.with_growth(XGrowPolicy::Automatic)); }),
         "Movable + Automatic + large maximum refused");
    need(throws_invalid([&] { XUntypedBuffer b(4096, movable.with_pool(pool)); }), "Movable + pool refused");
    need(throws_invalid([&] { XUntypedBuffer b(kSlotMax + 1, movable); }), "Movable + large initial refused");

    // Loads take the rule with the used size as the initial size.
    const auto wire = XUntypedBuffer::create<SlotRoot>(4096).save_verified<SlotRoot>();
    auto loaded = XUntypedBuffer::load_verified<SlotRoot>(wire);
    need(loaded.storage_kind() == XStorageKind::MovableSlot, "load_verified without maximum -> movable slot");
    auto loaded_auto = XUntypedBuffer::load_verified<SlotRoot>(wire,
        XUntypedBuffer::maximum_capacity(256u << 20).with_growth(XGrowPolicy::Automatic));
    need(loaded_auto.storage_kind() == XStorageKind::Vm, "Automatic load -> VM");
    auto raw = xbuffer_test::load_raw(XUntypedBuffer::create<SlotRoot>(4096).save());
    need(raw.storage_kind() == XStorageKind::MovableSlot, "unverified load -> movable slot");
}

void movable_grow() {
    auto b = XUntypedBuffer::create<SlotRoot>(1024);
    fill_explicit(b, 3, 40);
    const auto holes = b.free_block_count();
    const auto hole_bytes = b.free_block_bytes();
    need(holes > 0, "the sequence leaves a hole");
    const auto wire_before = b.save_verified<SlotRoot>();
    const auto* address = b.get_address();
    const auto epoch = b.epoch();
    const auto used = b.arena()->used_end;
    const auto old_class = b.reserved_bytes();

    need(b.grow(b.accessible_bytes()), "grow past the slot");
    need(b.get_address() != address && b.epoch() != epoch, "moved, epoch changed");
    need(b.reserved_bytes() > old_class && b.storage_kind() == XStorageKind::MovableSlot, "larger slot");
    need(b.arena()->used_end == used, "used_end kept");
    need(b.free_block_count() == holes && b.free_block_bytes() == hole_bytes, "free table kept");
    for (auto i = used; i < b.get_size(); ++i) need(b.data()[i] == 0, "bytes above used_end read zero");
    check(b, 3, 40);
    need(b.root<SlotRoot>().id == 3, "root reads the moved root");
    need(b.save_verified<SlotRoot>() == wire_before, "same wire after the move");

    // The moved owner keeps allocating: the owner word moved with it.
    // (Saves keep the logical size: shrink it to used_end first.)
    b.shrink_to_fit();
    need(b.grow(1024), "room after save");
    b.root<SlotRoot>().labels.emplace_back() = std::string(300, 'z');
    need(b.root<SlotRoot>().labels.back() == std::string(300, 'z'), "allocation after move");

    // Inside the slot grow() does not move.
    const auto* stay = b.get_address();
    const auto stay_epoch = b.epoch();
    need(b.grow(8), "grow inside slot");
    need(b.get_address() == stay && b.epoch() == stay_epoch, "in-slot grow keeps address");

    // Past SLOT_MAX the owner moves to VM and is pinned from then on.
    need(b.grow(kSlotMax), "grow past SLOT_MAX");
    need(b.storage_kind() == XStorageKind::Vm && b.address_stable(), "promoted to VM");
    need(b.maximum_capacity() == kDefault, "maximum kept");
    const auto* vm = b.get_address();
    need(b.grow(1u << 20) && b.get_address() == vm, "VM grow keeps address");
    check(b, 3, 40);

    // A grow over the maximum fails and changes nothing.
    auto c = XUntypedBuffer::create<SlotRoot>(1024);
    const auto* c_address = c.get_address();
    need(!c.grow(kDefault), "over maximum refused");
    need(c.get_address() == c_address && c.has_root<SlotRoot>(), "unchanged after refusal");
}

void grow_failures_are_atomic() {
    auto b = XUntypedBuffer::create<SlotRoot>(1024);
    fill_explicit(b, 5, 10);
    const auto bytes = b.copy_bytes();
    const auto* address = b.get_address();
    const auto epoch = b.epoch();
    detail::fail_next_vm_operation(detail::VmOperation::Reserve);
    need(!b.grow(b.accessible_bytes()), "slot acquisition failure");
    detail::clear_vm_failures();
    need(b.get_address() == address && b.epoch() == epoch && b.copy_bytes() == bytes, "unchanged");
    // A move to a larger slot makes no owner record (one is made on its
    // first use): an armed registration failure is not reached.
    detail::fail_next_registry_registration();
    need(b.grow(b.accessible_bytes()), "grow after failures");
    need(detail::pending_registry_failure, "a grow made an owner record");
    detail::clear_registry_failures();
    check(b, 5, 10);
}

void wire_equal_across_storage() {
    for (const std::size_t n : {std::size_t(3), std::size_t(500), std::size_t(20000)}) {
        auto vm = XUntypedBuffer::create<SlotRoot>(4096, pinned().with_growth(XGrowPolicy::Automatic));
        auto pinned_slot = XUntypedBuffer::create<SlotRoot>(4096,
            XUntypedBuffer::maximum_capacity(kSlotMax).with_growth(XGrowPolicy::Automatic));
        auto movable = XUntypedBuffer::create<SlotRoot>(1024);
        fill(vm, n, n);
        if (n * 4 + 4096 < kSlotMax / 2) fill(pinned_slot, n, n);
        fill_explicit(movable, n, n);
        const auto wire = vm.save_verified<SlotRoot>();
        if (n * 4 + 4096 < kSlotMax / 2) need(pinned_slot.save_verified<SlotRoot>() == wire, "pinned slot wire == VM wire");
#if XBUFFER_SCRUB_RESET
        need(movable.save_verified<SlotRoot>() == wire, "movable slot wire == VM wire");
#else
        // fill_explicit resets and refills: without XBUFFER_SCRUB_RESET the
        // blocks' slack keeps bytes of the attempt before, so the compact
        // wires are compared.
        need(movable.save_compact<SlotRoot>() == vm.save_compact<SlotRoot>(), "movable slot wire == VM wire");
#endif
        auto back = XUntypedBuffer::load_verified<SlotRoot>(wire);
        check(back, n, n);
        need(back.save_verified<SlotRoot>() == wire, "reload re-emits");
    }
}

void reload_onto_slots() {
    const auto small = [] { auto b = XUntypedBuffer::create<SlotRoot>(4096, pinned()); fill(b, 1, 5); return b.save_verified<SlotRoot>(); }();
    const auto mid = [] { auto b = XUntypedBuffer::create<SlotRoot>(4096, pinned().with_growth(XGrowPolicy::Automatic)); fill(b, 2, 5000); return b.save_verified<SlotRoot>(); }();
    const auto big = [] { auto b = XUntypedBuffer::create<SlotRoot>(4096, pinned().with_growth(XGrowPolicy::Automatic)); fill(b, 4, 90000); return b.save_verified<SlotRoot>(); }();

    auto b = XUntypedBuffer::load_verified<SlotRoot>(small);
    need(b.storage_kind() == XStorageKind::MovableSlot, "small load on a slot");
    const auto* address = b.get_address();
    b.reload_verified<SlotRoot>(small);
    need(b.get_address() == address, "fitting reload stays");
    check(b, 1, 5);
    b.reload_verified<SlotRoot>(mid);
    need(b.get_address() != address && b.storage_kind() == XStorageKind::MovableSlot, "larger reload moves to a larger slot");
    check(b, 2, 5000);
    need(b.save_verified<SlotRoot>() == mid, "mid re-emits");
    const auto* mid_address = b.get_address();
    b.reload_verified<SlotRoot>(small);
    need(b.get_address() == mid_address, "no downgrade on a smaller reload");
    check(b, 1, 5);
    for (auto i = b.arena()->used_end; i < b.get_size(); ++i) need(b.data()[i] == 0, "old bytes above used_end cleared");
    b.reload_verified<SlotRoot>(big);
    need(b.storage_kind() == XStorageKind::Vm, "reload above SLOT_MAX moves to VM");
    check(b, 4, 90000);
    need(b.save_verified<SlotRoot>() == big, "big re-emits");

    // A pinned slot never moves: its slot holds the whole maximum.
    auto p = XUntypedBuffer::load_verified<SlotRoot>(
        small, XUntypedBuffer::maximum_capacity(kSlotMax).with_growth(XGrowPolicy::Automatic));
    need(p.storage_kind() == XStorageKind::PinnedSlot, "pinned slot");
    const auto* p_address = p.get_address();
    p.reload_verified<SlotRoot>(mid);
    need(p.get_address() == p_address, "pinned slot reload stays");
    check(p, 2, 5000);
}

void owners_without_storage() {
    const auto wire = [] { auto b = XUntypedBuffer::create<SlotRoot>(4096); fill_explicit(b, 9, 30); return b.save_verified<SlotRoot>(); }();
    XUntypedBuffer empty;
    empty.reload_verified<SlotRoot>(wire);
    need(empty.storage_kind() == XStorageKind::MovableSlot && empty.maximum_capacity() == kDefault, "storage on demand");
    check(empty, 9, 30);

    // A moved-from buffer has no storage either.
    XUntypedBuffer moved(std::move(empty));
    empty.reload_verified<SlotRoot>(wire);
    check(empty, 9, 30);
    check(moved, 9, 30);
}

// Nonzero bytes written the way the library writes them: in blocks below
// used_end, so every byte past used_end stays zero (N2).
void dirty_with_block(XUntypedBuffer& b, std::size_t bytes) {
    auto* block = b.arena()->allocate_aligned(bytes, 8);
    std::memset(block, 0xee, bytes);
}

void need_zero_past_header(const XUntypedBuffer& b, const char* what) {
    for (std::size_t i = 48; i < b.get_size(); ++i) need(b.data()[i] == 0, what);
}

// A freed slot's next owner (the thread cache hands back the most recent
// slot of a class first) reads only zero bytes, now and as it grows: after
// content that reached the slot's end, after content that used part of it
// (only that part is cleared), after a reset that left the old content past
// the new used_end, and after a load that ended below what the slot held.
// A pooled mapping handed to the pool's next taker reads zero the same way.
void reused_slots_read_zero() {
    const void* slot = nullptr;
    auto take = [&](const char* what) {
        XUntypedBuffer b(3000);
        need(b.get_address() == slot, "same slot reused");
        need_zero_past_header(b, what);
        need(b.grow(b.accessible_bytes() - b.get_size()), "grow in reused slot");
        need_zero_past_header(b, what);
        return b;
    };
    {
        XUntypedBuffer b(3000);
        need(b.grow(b.accessible_bytes() - b.get_size()), "fill the slot");
        dirty_with_block(b, b.get_size() - 48);
        slot = b.get_address();
    }
    {
        XUntypedBuffer b = take("reused slot cleared");
        dirty_with_block(b, 1000);
    }
    {
        XUntypedBuffer b = take("partly used slot cleared");
        dirty_with_block(b, 2500);
        (void)b.reset<SlotRoot>();
        dirty_with_block(b, 100);
    }
    const auto small_wire = XUntypedBuffer::create<SlotRoot>(1024).save_verified<SlotRoot>();
    {
        XUntypedBuffer b = take("slot left with reset content cleared");
        dirty_with_block(b, 3000);
        b.reload_verified<SlotRoot>(small_wire);
    }
    { XUntypedBuffer b = take("slot reloaded with less content cleared"); }

    XBufferPool pool(XBufferPool::Limits{2, 1u << 26, 1u << 26});
    const auto pooled = XUntypedBuffer::maximum_capacity(1024 * 1024).with_pool(pool);
    {
        XUntypedBuffer b(16384, pooled);
        dirty_with_block(b, 16384 - 48);
    }
    {
        XUntypedBuffer b(4096, pooled);
        need(pool.stats().hits == 1, "pooled mapping reused");
        need_zero_past_header(b, "pooled mapping cleared");
        need(b.grow(16384 - b.get_size()), "grow the pooled mapping");
        need_zero_past_header(b, "pooled mapping grown range cleared");
        dirty_with_block(b, 3000);
    }
    {
        XUntypedBuffer b(16384, pooled);
        need(pool.stats().hits == 2, "pooled mapping reused again");
        need_zero_past_header(b, "partly used pooled mapping cleared");
    }
}

void growth_policy_switch_pins() {
    auto b = XUntypedBuffer::create<SlotRoot>(1024);
    fill_explicit(b, 11, 20);
    const auto epoch = b.epoch();
    b.set_growth_policy(XGrowPolicy::Automatic);
    need(b.storage_kind() == XStorageKind::Vm && b.epoch() != epoch, "Automatic pins the owner on VM");
    check(b, 11, 20);
    auto& r = b.root<SlotRoot>();
    const auto* address = b.get_address();
    for (std::uint32_t i = 0; i < 100000; ++i) r.values.push_back(i);
    need(b.get_address() == address && &b.root<SlotRoot>() == &r, "Automatic growth in place");
}

void reset_and_swap() {
    auto a = XUntypedBuffer::create<SlotRoot>(1024);
    fill_explicit(a, 12, 50);
    const auto* address = a.get_address();
    (void)a.reset<SlotRoot>();
    need(a.get_address() == address && a.root<SlotRoot>().values.empty(), "reset keeps the slot");

    auto vm = XUntypedBuffer::create<SlotRoot>(4096, pinned());
    fill(vm, 13, 50);
    fill_explicit(a, 12, 50);
    a.swap(vm);
    check(a, 13, 50);
    check(vm, 12, 50);
    need(a.storage_kind() == XStorageKind::Vm && vm.storage_kind() == XStorageKind::MovableSlot, "kind follows storage");
    vm.root<SlotRoot>().labels.emplace_back() = "after swap";
    need(vm.grow(vm.accessible_bytes()), "grow after swap");
    need(vm.root<SlotRoot>().labels.back() == "after swap", "content after swap and move");
}

void cross_thread_release() {
    std::vector<XUntypedBuffer> made;
    std::thread producer([&] {
        for (int i = 0; i < 2000; ++i) {
            auto b = XUntypedBuffer::create<SlotRoot>(1024 + (i % 7) * 4096);
            b.root<SlotRoot>().id = std::uint64_t(i);
            made.push_back(std::move(b));
        }
    });
    producer.join();
    std::thread consumer([&] {
        for (std::size_t i = 0; i < made.size(); ++i) need(made[i].root<SlotRoot>().id == i, "cross-thread content");
        made.clear();
    });
    consumer.join();
    const auto stats = XBufferCore::slot_storage_stats();
    need(stats.chunks > 0 && stats.global_free_slots > 0, "consumer thread exit returned its cache");
    XBufferCore::trim_slot_storage();
    XUntypedBuffer after(30000);
    for (std::size_t i = 48; i < after.get_size(); ++i) need(after.data()[i] == 0, "slot after trim reads zero");
}

#if defined(__linux__)
// Whether MADV_DONTNEED really drops a page here (an emulator may ignore it).
bool dontneed_drops_pages(std::size_t page) {
    void* p = ::mmap(nullptr, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return false;
    static_cast<volatile char*>(p)[0] = 1;
    unsigned char resident = 1;
    const bool dropped = ::madvise(p, page, MADV_DONTNEED) == 0 && ::mincore(p, page, &resident) == 0 &&
                         (resident & 1) == 0 && static_cast<volatile char*>(p)[0] == 0;
    ::munmap(p, page);
    return dropped;
}
#endif

// Free slots of a page or more give back every page when trimmed (or above
// the retention budget), the header page included: their list then lives
// outside the slots. Taken again (before any new chunk is carved), they read
// zero past the header and grow like fresh slots.
void trimmed_slots_keep_no_pages() {
    for (const std::size_t size : {std::size_t(3000), std::size_t(12000), std::size_t(60000)}) {
        std::vector<const char*> slots;
        std::size_t slot_bytes = 0;
        {
            std::vector<XUntypedBuffer> made;
            for (int i = 0; i < 200; ++i) {
                XUntypedBuffer b(size);
                need(b.storage_kind() == XStorageKind::MovableSlot, "trim test: a slot");
                need(b.grow(b.accessible_bytes() - b.get_size()), "trim test: fill the slot");
                dirty_with_block(b, b.get_size() - 48);
                slot_bytes = b.reserved_bytes();
                const auto at = reinterpret_cast<std::uintptr_t>(b.get_address()) & ~std::uintptr_t(slot_bytes - 1);
                slots.push_back(reinterpret_cast<const char*>(at));
                made.push_back(std::move(b));
            }
        }
        const auto before = XBufferCore::slot_storage_stats();
        XBufferCore::trim_slot_storage();
        const auto trimmed = XBufferCore::slot_storage_stats();
        need(trimmed.global_free_slots >= before.global_free_slots, "trim keeps every free slot");
#if defined(__linux__)
        const auto page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
        if (slot_bytes >= page && dontneed_drops_pages(page)) {
            need(trimmed.discarded_slots >= before.discarded_slots + slots.size(), "trim gave back every slot");
            std::vector<unsigned char> resident(slot_bytes / page);
            for (const char* at : slots) {
                need(::mincore(const_cast<char*>(at), slot_bytes, resident.data()) == 0, "mincore");
                for (const auto r : resident) need((r & 1) == 0, "a trimmed slot keeps no page");
            }
        }
#endif
        std::vector<XUntypedBuffer> again;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            XUntypedBuffer b(size);
            need_zero_past_header(b, "slot taken after trim reads zero");
            need(b.grow(b.accessible_bytes() - b.get_size()), "grow in a slot taken after trim");
            need_zero_past_header(b, "slot taken after trim reads zero after grow");
            dirty_with_block(b, b.get_size() - 48);
            again.push_back(std::move(b));
        }
        need(XBufferCore::slot_storage_stats().chunks == trimmed.chunks, "trimmed slots taken before carving");
    }
}

// The retention budget counts the page a small object dirtied, not its few
// bytes: destroying more small buffers than the budget has pages gives the
// pages of the others back.
void freed_slots_keep_the_budget() {
    const std::size_t page = detail::SlotSlab::page_size();
    constexpr std::size_t budget = detail::SlotGeometry::retain_bytes;
    if (page - 64 > kSlotMax || budget > (std::size_t(64) << 20)) return;
    const std::size_t kept = budget / page, more = kept / 4, cached = 64;  // (a thread's own list: 64 at most)
    XBufferCore::trim_slot_storage();
    const auto before = XBufferCore::slot_storage_stats();
    std::vector<const char*> slots;
    {
        std::vector<XUntypedBuffer> made;
        for (std::size_t i = 0; i < kept + more; ++i) {
            auto b = XUntypedBuffer::create<SlotRoot>(page - 64);  // a slot of one page
            b.root<SlotRoot>().id = i;
            need(b.reserved_bytes() == page, "budget test: a slot of one page");
            const auto at = reinterpret_cast<std::uintptr_t>(b.get_address()) & ~std::uintptr_t(page - 1);
            slots.push_back(reinterpret_cast<const char*>(at));
            made.push_back(std::move(b));
        }
    }
    const auto after = XBufferCore::slot_storage_stats();
    need(after.global_free_dirty_bytes <= budget, "free slots stay within the budget");
    need(after.discarded_slots >= before.discarded_slots + more - cached, "slots past the budget give their page back");
#if defined(__linux__)
    if (dontneed_drops_pages(page)) {
        std::size_t resident = 0;
        for (const char* at : slots) {
            unsigned char in = 0;
            need(::mincore(const_cast<char*>(at), page, &in) == 0, "mincore");
            resident += in & 1u;
        }
        need(resident <= kept + cached, "free slots keep no more pages than the budget");
    }
#endif
    XBufferCore::trim_slot_storage();
}

void compaction_onto_slot() {
    auto b = XUntypedBuffer::create<SlotRoot>(1024);
    fill_explicit(b, 14, 300);
    auto compacted = XCompactor::compact<SlotRoot>(b);
    need(compacted.storage_kind() == XStorageKind::MovableSlot, "compaction target on a slot");
    check(compacted, 14, 300);
}
} // namespace

int main() {
    if (kSlotMax == 0) {
        std::cout << "Slot storage disabled at build time; skipped\n";
        return 0;
    }
    const char* stage = "";
    try {
        stage = "storage_rule"; storage_rule();
        stage = "movable_grow"; movable_grow();
        stage = "grow_failures_are_atomic"; grow_failures_are_atomic();
        stage = "wire_equal_across_storage"; wire_equal_across_storage();
        stage = "reload_onto_slots"; reload_onto_slots();
        stage = "owners_without_storage"; owners_without_storage();
        stage = "reused_slots_read_zero"; reused_slots_read_zero();
        stage = "growth_policy_switch_pins"; growth_policy_switch_pins();
        stage = "reset_and_swap"; reset_and_swap();
        stage = "cross_thread_release"; cross_thread_release();
        stage = "trimmed_slots_keep_no_pages"; trimmed_slots_keep_no_pages();
        stage = "freed_slots_keep_the_budget"; freed_slots_keep_the_budget();
        stage = "compaction_onto_slot"; compaction_onto_slot();
    } catch (const std::exception& e) {
        std::cerr << "test_slot_storage FAILED in " << stage << ": " << e.what() << "\n";
        return 1;
    }
    std::cout << "Slot storage tests passed\n";
    return 0;
}
