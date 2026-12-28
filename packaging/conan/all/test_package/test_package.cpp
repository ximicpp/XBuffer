// A program that uses an installed package: the core and one extension.
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/version.hpp>
#include <xbuffer/xbuffer.hpp>

#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

struct Item {
    std::uint32_t id;
    XString name;
};
struct Inventory {
    std::uint64_t revision;
    XVector<Item> items;
};
XBUFFER_RECORD(Item, id, name)
XBUFFER_RECORD(Inventory, revision, items)
XBUFFER_MESSAGE(Inventory, "package.Inventory")

int main() {
    XBuffer<Inventory> sent, received;
    std::string message, frame;
    XDeltaSender<Inventory> sender;
    XDeltaReceiver<Inventory> receiver;
    const XStatus filled = sent.edit([](Inventory& inventory) {
        inventory.revision = 1;
        inventory.items.emplace_back().name = "first";
    });
    const bool ok = filled && sent.pack(message) &&
                    XReceiver<XLink::untrusted>(4096).load(received, message) &&
                    sender.next(sent, frame) && receiver.apply(received, frame, 4096) &&
                    received.read([](const Inventory& inventory) {
                        return inventory.revision == 1 && inventory.items[0].name == "first";
                    });
    std::printf("XBuffer %s package: %s\n", XBUFFER_VERSION_STRING, ok ? "OK" : "MISMATCH");
    return ok ? 0 : 1;
}
