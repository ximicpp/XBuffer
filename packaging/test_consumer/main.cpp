// Smoke test of an installed package: create, change in place, save, load
// (validating), change the received copy and check what was read back; and a
// batch of fixed-size messages (installed since 2.2.0; little-endian hosts);
// and a hash map (installed since 2.3.0).
// With the vcpkg feature big-endian (XBUFFER_PORTABLE=1) the wire also goes
// through contrib/portable, as a big-endian host's would; on a little-endian
// host those calls do nothing.
#if defined(XBUFFER_PORTABLE) && XBUFFER_PORTABLE
#include <xbuffer_portable.hpp>  // before any XBuffer header (contrib/portable/README.md)
#endif
#include <xbuffer.hpp>
#if XBUFFER_VERSION_AT_LEAST(2, 2, 0)
#include <xbuffer_fixed_message.hpp>
#endif
#if XBUFFER_VERSION_AT_LEAST(2, 3, 0)
#include <xbuffer_hash_map.hpp>
#endif

#include <bit>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <string>

using namespace xbuffer;

struct Item {
    std::uint32_t id{};
    XString name;
};
XBUFFER_RECORD(Item, id, name)

struct Inventory {
    std::uint64_t revision{};
    XVector<Item> items;
};
XBUFFER_RECORD(Inventory, revision, items)
XBUFFER_REGISTER_SCHEMA_NAME(Inventory, "package.Inventory")

struct Move {
    std::uint32_t unit{};
    std::int32_t x{};
    std::int32_t y{};
};
XBUFFER_RECORD(Move, unit, x, y)
XBUFFER_REGISTER_SCHEMA_NAME(Move, "package.Move")

// A template, so that a big-endian host does not compile what it refuses.
template <class M>
bool fixed_messages_ok() {
#if XBUFFER_VERSION_AT_LEAST(2, 2, 0)
    if constexpr (std::endian::native == std::endian::little) {
        alignas(8) std::byte wire[64];
        const M moves[] = {{1, 10, -10}, {2, 20, -20}};
        const std::size_t bytes = write_fixed_batch<M>(wire, moves);
        const auto batch = view_fixed_batch<M>(std::span<const std::byte>(wire, bytes));
        return batch && batch.records.size() == 2 && batch.records[1].unit == 2 && batch.records[1].y == -20;
    }
#endif
    return true;
}

#if XBUFFER_VERSION_AT_LEAST(2, 3, 0)
struct Stock {
    XHashMap<std::uint32_t, std::int32_t> counts;
};
XBUFFER_RECORD(Stock, counts)
XBUFFER_REGISTER_SCHEMA_NAME(Stock, "package.Stock")

bool hash_map_ok() {
    auto stock = XBuffer<Stock>::create(4096);
    for (std::uint32_t i = 0; i < 100; ++i) stock.root().counts()[i] = std::int32_t(i);
    const auto received = XBuffer<Stock>::load(stock.save_compact());
    return received.read([](const Stock& s) { return s.counts.size() == 100 && s.counts.at(42) == 42; });
}
#else
bool hash_map_ok() { return true; }
#endif

int main() {
    auto sender = XBuffer<Inventory>::create(1024);
    auto root = sender.root();
    root.revision() = 1;
    auto item = root.items().emplace_back();
    item.id() = 7;
    item.name() = "first";
    std::string wire;
    sender.save_verified_into(wire);
#if defined(XBUFFER_PORTABLE) && XBUFFER_PORTABLE
    if (!xbuffer::portable::to_wire<Inventory>(wire)) return 1;
    std::span<std::byte> received(reinterpret_cast<std::byte*>(wire.data()), wire.size());
    if (!xbuffer::portable::to_host<Inventory>(received)) return 1;
    std::cout << "contrib/portable: XBUFFER_PORTABLE=1\n";
#endif

    auto receiver = XBuffer<Inventory>::load(wire);
    receiver.root().items()[0].name() = "renamed on the receiver";
    receiver.root().revision() = 2;

    const bool ok = receiver.read([](const Inventory& inventory) {
        return inventory.revision == 2 && inventory.items.size() == 1 && inventory.items[0].id == 7 &&
               inventory.items[0].name.view() == "renamed on the receiver";
    });
    if (!fixed_messages_ok<Move>()) {
        std::cout << "fixed-size messages: MISMATCH\n";
        return 1;
    }
    if (!hash_map_ok()) {
        std::cout << "hash map: MISMATCH\n";
        return 1;
    }
    std::cout << "XBuffer " << XBUFFER_VERSION_STRING << " package: " << (ok ? "OK" : "MISMATCH") << "\n";
    return ok ? 0 : 1;
}
