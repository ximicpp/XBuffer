// Pin quarantine (XBUFFER_PIN_QUARANTINE, set by XBUFFER_HARDENED): a block
// retired inside a pin scope is held until the scope closes. Checked here:
//  - replacing the content inside a scope (clone_into, try_clone_into, a
//    receiver reload, reset) drops the old content's held blocks, also for a
//    scope that holds no block of the new content: the scope's close retires
//    nothing into the new content;
//  - a recomputed free state with no room for its directory is returned as
//    capacity_exceeded by try_save_verified and try_save_verified_into (also
//    without exceptions), and the buffer stays usable; with pin quarantine a
//    compact save does not recompute the free directory, inside the scope or
//    after it;
//  - a held block whose listing fails is lost to reuse until the next image
//    recovers it from the live graph: inside the scope neither held block is
//    reused or touched, and the save after it is a complete image a full
//    receiver loads.
// In other builds retired blocks are reused at once and the same calls are
// checked where they apply. Built as test_pin_quarantine, _hardened, _noexc
// and _hardened_noexc.
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
using namespace xbuffer;

struct QuarantineTown {
    std::uint64_t tick{};
    XVector<std::uint32_t> inventory;
    XString name;
};
XBUFFER_RECORD(QuarantineTown, tick, inventory, name)
XBUFFER_REGISTER_SCHEMA_NAME(QuarantineTown, "test.pin_quarantine.Town")

struct QuarantineCoin {
    std::uint64_t value{};
};
XBUFFER_RECORD(QuarantineCoin, value)
XBUFFER_REGISTER_SCHEMA_NAME(QuarantineCoin, "test.pin_quarantine.Coin")

#if defined(__cpp_exceptions)
// Allocation failure on demand (the held-block list's growth, below).
namespace {
int fail_allocation_countdown = 0;
}
void* operator new(std::size_t n) {
    if (fail_allocation_countdown > 0 && --fail_allocation_countdown == 0) throw std::bad_alloc();
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#endif

namespace {
using Town = XBuffer<QuarantineTown>;
using Coin = XBuffer<QuarantineCoin>;
constexpr XSaveOptions dense{.emission = XWireEmission::dense};

void require(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "pin quarantine: %s\n", what);
        std::exit(1);
    }
}

MaximumCapacity limit() { return XUntypedBuffer::maximum_capacity(1u << 20); }

Town initial() {
    auto town = Town::create(8192, limit());
    require(town.edit([](QuarantineTown& r) {
        r.tick = 1;
        r.inventory.reserve(32);
        for (unsigned i = 0; i != 32; ++i) r.inventory.push_back(200 + i);
        r.name = "town with a building behind the inventory block";
    }), "initial edit");
    return town;
}

// Retires the inventory's block (held in the scope with pin quarantine).
void grow(QuarantineTown& r) {
    r.tick = 2;
    r.inventory.reserve(160);
    r.inventory.push_back(932);
}

void replace_content_during_edit() {
    auto incoming = initial();
    incoming.plain_root().inventory[0] = 751;
    const auto saved = incoming.save_verified(dense);
    XReceiver<XLink::from_client> rx(limit());
    for (unsigned op = 0; op != 4; ++op) {
        auto dst = initial();
        require(dst.edit([&](QuarantineTown& previous) {
            grow(previous);
            // The replacement ends this lineage. previous is not used again.
            if (op == 0) incoming.clone_into(dst);
            else if (op == 1) require(bool(incoming.try_clone_into(dst)), "replace by result clone");
            else if (op == 2) require(bool(rx.reload(dst, saved)), "replace by reload");
            else (void)dst.reset();
        }), "replacement edit closed");
        const auto final_wire = dst.save_verified(dense);
        require(bool(Town::try_load(final_wire, limit())), "old held blocks did not retire replacement bytes");
        if (op == 3) require(dst.plain_root().inventory.empty(), "new root stayed empty");
        else require(final_wire == saved, "replacement bytes survived old scope exit");
    }
}

void no_directory_space() {
    constexpr auto size = XWIRE_PAYLOAD_BEGIN + sizeof(QuarantineCoin) + 8u;
    auto purse = Coin::create(size, XUntypedBuffer::maximum_capacity(size));
    require(purse.edit([&](QuarantineCoin& r) {
        r.value = 39;
        auto alloc = purse.raw().allocator<std::uint64_t>();
        alloc.deallocate(alloc.allocate(1), 1);
        // With pin quarantine a compact save does not recompute the free
        // directory (it walks the live graph); builds without it keep the
        // ordinary compact path, which recomputes it first and needs room.
        if constexpr (detail::pin_quarantine) {
            auto compact = purse.try_save_compact();
            require(compact && bool(Coin::try_load(*compact)), "compact needs only the live root");
        }
    }), "capacity error leaves edit usable");
    // No room for the directory the retired block needs: the image is
    // refused with the error returned, the buffer stays usable.
    auto image = purse.try_save_verified(dense);
    require(!image && image.code() == XErrc::capacity_exceeded, "unrepresentable image returns its error");
    std::string out = "previous";
    const XStatus into = purse.try_save_verified_into(out, dense);
    require(!into && into.code() == XErrc::capacity_exceeded, "unrepresentable image returns its error (into)");
    require(purse.plain_root().value == 39, "the buffer stays usable");
    if constexpr (detail::pin_quarantine) {
        auto compact = purse.try_save_compact();
        require(compact && Coin::load(*compact).plain_root().value == 39, "recover after release of tiny hole");
    }
}

void unlisted_block() {
#if defined(__cpp_exceptions)
    if constexpr (detail::pin_quarantine) {
        auto live = Coin::create(65536, limit());
        live.plain_root().value = 5;
        auto alloc = live.raw().allocator<std::uint64_t>();
        auto* block = alloc.allocate(12);
        auto* listed = alloc.allocate(4);
        std::memset(block, 0x21, 96);
        std::memset(listed, 0x22, 32);
        require(live.edit([&](QuarantineCoin&) {
            fail_allocation_countdown = 1;
            alloc.deallocate(block, 12);
            const bool listing_failed = fail_allocation_countdown == 0;
            fail_allocation_countdown = 0;
            require(listing_failed, "the held-block list could not grow");
            alloc.deallocate(listed, 4);
            // A compact save does not recompute the free directory in the
            // scope: neither block becomes reusable before the scope closes.
            require(bool(live.try_save_compact()), "compact save with an unlisted block");
            auto* again = alloc.allocate(12);
            auto* other = alloc.allocate(4);
            require(again != block && other != listed, "held blocks are not reused in the scope");
            require(reinterpret_cast<const unsigned char*>(block)[0] == 0x21 &&
                    reinterpret_cast<const unsigned char*>(listed)[0] == 0x22, "the held blocks stay untouched");
            alloc.deallocate(again, 12);
            alloc.deallocate(other, 4);
        }), "unlisted edit");
        const auto after = live.save_verified(dense);
        auto back = Coin::try_load(after, limit());
        require(back && back->plain_root().value == 5, "the next image recovers the block");
    }
#endif
}
}  // namespace

int main() {
    replace_content_during_edit();
    no_directory_space();
    unlisted_block();
    std::printf("pin quarantine: ok (pin quarantine %s)\n", detail::pin_quarantine ? "on" : "off");
}
