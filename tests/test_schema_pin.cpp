// K7 schema pins: a matching pin compiles; schema_pin<T>() reproduces the pin
// text; the pinned text is the same signature that feeds the wire schema hash.
// refused/records.cpp has a pin that does not match.
#include "xbuffer.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>

namespace xo = xbuffer;

namespace pin {
enum class Kind : std::uint8_t { a, b, c };
struct Inner {
    std::uint32_t id{};
    bool active{};
    xbuffer::XString name;
};
struct Root {
    std::uint64_t epoch{};
    xbuffer::XString title;
    xbuffer::XVector<Inner> items;
    xbuffer::XSet<std::int32_t> keys;
    xbuffer::XMap<xbuffer::XString, std::uint64_t> attrs;
    Kind kinds[3]{};
    double weight{};
    std::int16_t level{};
};
} // namespace pin
XBUFFER_RECORD_DERIVED(pin::Inner, (), id, active, name)
XBUFFER_RECORD_DERIVED(pin::Root, (), epoch, title, items, keys, attrs, kinds, weight, level)

XBUFFER_REGISTER_SCHEMA_NAME(pin::Root, "test.schema_pin.root")

XBUFFER_PIN_SCHEMA(pin::Inner, "record[s:20,a:4]{@0:u32,@4:bool,@8:xstring[s:12,a:4]{data:rel32,size:u32,capacity:u32}{inline:10}}");
XBUFFER_PIN_SCHEMA(pin::Root,
    "record[s:80,a:8]{@0:u64,@8:xstring[s:12,a:4]{data:rel32,size:u32,capacity:u32}{inline:10},@20:xvector[s:12,a:4]{data:rel32,size:u32,capacity:u32}<record[s:20,a:4]{@0:u32,@4:bool,@8:xstring[s:12,a:4]{data:rel32,size:u32,capacity:u32}{inline:10}}>,@32:xflatset[s:12,a:4]{data:rel32,size:u32,capacity:u32}<i32>,@44:xflatmap[s:12,a:4]{data:rel32,size:u32,capacity:u32}<xstring[s:12,a:4]{data:rel32,size:u32,capacity:u32}{inline:10},u64>,@56:array[3]<enum<u8char>>,@64:f64,@72:i16}");

namespace {
[[noreturn]] void fail(const std::string& message) {
    std::cerr << "test_schema_pin FAILED: " << message << "\n";
    std::exit(1);
}
}

int main() {
    // Block scope works too.
    XBUFFER_PIN_SCHEMA(pin::Inner, "record[s:20,a:4]{@0:u32,@4:bool,@8:xstring[s:12,a:4]{data:rel32,size:u32,capacity:u32}{inline:10}}");

    const auto line = xo::schema_pin<pin::Root>("pin::Root");
    // wire_abi_signature returns the text by value; keep it alive for the view.
    const auto signature_text = xo::wire_abi_signature<pin::Root>();
    const std::string_view signature(signature_text);
    if (line != "XBUFFER_PIN_SCHEMA(pin::Root, \"" + std::string(signature) + "\");")
        fail("schema_pin<T>() does not reproduce the pin line: " + line);
    static_assert(xo::detail::schema_pin_matches<pin::Root>(
        std::string_view(xo::wire_abi_signature<pin::Root>())));
    static_assert(!xo::detail::schema_pin_matches<pin::Root>("record[s:8,a:8]{@0:u64}"));

    // The pin is exactly the layout that the wire schema hash covers.
    auto buffer = xo::XBuffer<pin::Root>::create(4096);
    const auto wire = buffer.save_verified();
    xo::XWireHeader header{};
    std::memcpy(&header, wire.data(), sizeof(header));
    if (header.schema_hash != xo::wire_schema_hash_v<pin::Root>())
        fail("wire header does not carry wire_schema_hash_v");
    std::cout << line << "\n" << xo::schema_pin<pin::Inner>("pin::Inner") << "\n";
    std::cout << "schema pins: match compiles, generator reproduces the pin\n";
    return 0;
}
