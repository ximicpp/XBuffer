// Which types may be sent, what a signature names, and a typed buffer that serves only the type it holds: another type,
// even one with the same members and another name, is refused, and so is a root of bytes that nothing has checked.
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>

#include "../xbuffer.hpp"
#include "raw_root.hpp"  // load_raw, raw_root (tests/support)

using namespace xbuffer;

struct WireRoot {
    std::int32_t id{0};
    XString title;
    XBlob blob;
    XVector<std::uint32_t> values;
    XSet<std::int32_t> ids;
    XMap<std::int32_t, XString> names;
};
struct SameMembers {
    std::int32_t id{0};
    XString title;
    XBlob blob;
    XVector<std::uint32_t> values;
    XSet<std::int32_t> ids;
    XMap<std::int32_t, XString> names;
};
struct HasLong { long value; };
struct HasWchar { wchar_t value; };
struct HasLongDouble { long double value; };
struct HasPointer { std::int32_t* ptr; };
struct BaseRecord { std::int32_t base; };
struct DerivedRecord : BaseRecord { std::int32_t extra; };
struct ExtendedString : XString { std::int32_t extra; };
struct ExtendedMap : XMap<std::int32_t, std::int32_t> { std::int32_t extra; };
XBUFFER_RECORD_DERIVED(WireRoot, (), id, title, blob, values, ids, names)
XBUFFER_RECORD_DERIVED(SameMembers, (), id, title, blob, values, ids, names)
XBUFFER_RECORD_DERIVED(HasLong, (), value)
XBUFFER_RECORD_DERIVED(HasWchar, (), value)
XBUFFER_RECORD_DERIVED(HasLongDouble, (), value)
XBUFFER_RECORD_DERIVED(HasPointer, (), ptr)
XBUFFER_RECORD_DERIVED(BaseRecord, (), base)
XBUFFER_RECORD_DERIVED(DerivedRecord, (BaseRecord), extra)
XBUFFER_RECORD_DERIVED(ExtendedString, (xbuffer::XString), extra)
XBUFFER_RECORD_DERIVED(ExtendedMap, (xbuffer::XMap<int, int>), extra)
XBUFFER_REGISTER_SCHEMA_NAME(WireRoot, "test.WireRoot")
XBUFFER_REGISTER_SCHEMA_NAME(SameMembers, "test.SameMembers")

static_assert(is_wire_admitted_v<XBlob> && is_wire_admitted_v<WireRoot> && is_wire_admitted_v<SameMembers>);
// long is std::int64_t on 64-bit Linux, another type of the same size on macOS, and 32 bits on Windows.
static_assert(is_wire_admitted_v<HasLong> == (std::is_same_v<long, std::int32_t> || std::is_same_v<long, std::int64_t>));
static_assert(!is_wire_admitted_v<HasWchar> && !is_wire_admitted_v<HasLongDouble> && !is_wire_admitted_v<HasPointer>);
static_assert(!is_wire_admitted_v<DerivedRecord> && !is_wire_admitted_v<ExtendedString> && !is_wire_admitted_v<ExtendedMap>);

static_assert(wire_schema_hash_v<WireRoot>() != wire_schema_hash_v<SameMembers>());
static_assert(wire_root_type_id_v<WireRoot>() != wire_root_type_id_v<SameMembers>());

namespace {
template <class T>
bool names(std::string_view part) {
    constexpr auto signature = wire_abi_signature<T>();
    return std::string_view(signature).find(part) != std::string_view::npos;
}

template <class Operation>
bool throws(Operation&& operation) {
    try {
        operation();
    } catch (const XException&) {
        return true;
    }
    return false;
}

void only_the_type_it_holds() {
    XBuffer<WireRoot> buffer{XUntypedBuffer(4096)};
    auto& root = *buffer.raw().make<WireRoot>();
    root.id = 7;
    root.title = "wire-root";
    root.blob.push_back(std::byte{0x10});
    root.blob.push_back(std::byte{0x20});
    root.values.push_back(11);
    root.ids.insert(5);
    root.names.emplace(2, "two");
    assert(buffer.raw().matches_schema<WireRoot>() && buffer.raw().bytes().size() == buffer.get_size());

    const std::string wire = buffer.save_verified();
    XWireHeader header{};
    std::memcpy(&header, wire.data(), sizeof header);
    assert(header.magic == XWIRE_MAGIC);
    assert(XBUFFER_DETAIL_BIG_ENDIAN || std::memcmp(wire.data(), "XO\x03\x00", 4) == 0);  // host order
    assert(header.extent_count == 0 && wire.size() == header.used_bytes);

    auto loaded = XUntypedBuffer::load_verified<WireRoot>(std::as_bytes(std::span(wire)));
    assert(loaded.matches_schema<WireRoot>() && !loaded.matches_schema<SameMembers>());
    const auto& r = loaded.root<WireRoot>();
    assert(r.id == 7 && r.title == "wire-root" && r.blob.size() == 2 && r.blob[1] == std::byte{0x20});
    assert(r.values[0] == 11 && r.ids.contains(5) && r.names.find(2)->second == "two");
    assert(throws([&] { (void)loaded.root<SameMembers>(); }) && throws([&] { (void)loaded.make<SameMembers>(); }));
    assert(throws([&] { (void)loaded.save_verified<SameMembers>(); }));
    assert(throws([&] { (void)XUntypedBuffer::load_verified<SameMembers>(wire); }));
    assert(throws([&] { (void)XBuffer<SameMembers>::load(wire); }));
}

void unchecked_bytes_have_no_root() {
    auto buffer = XUntypedBuffer::create<WireRoot>(4096);
    buffer.root<WireRoot>().id = 99;
    const std::string bytes = buffer.save();
    for (auto* load : {+[](const std::string& b) { return xbuffer_test::load_raw(b); },
                       +[](const std::string& b) { return xbuffer_test::load_raw(std::as_bytes(std::span(b))); }}) {
        auto loaded = load(bytes);
        assert(!loaded.matches_schema<WireRoot>() && throws([&] { (void)loaded.root<WireRoot>(); }));
        assert(throws([&] { (void)loaded.save_verified<WireRoot>(); }));
        assert(xbuffer_test::raw_root<WireRoot>(loaded).id == 99);
    }
}
}  // namespace

int main() {
    assert(names<XString>("[s:12,a:4]{data:rel32,size:u32,capacity:u32}"));
    assert(names<XVector<std::uint32_t>>("xvector"));
    assert((names<XMap<int, XString>>("xflatmap") && names<XSet<int>>("xflatset")));
    only_the_type_it_holds();
    unchecked_bytes_have_no_root();
    std::cout << "OK\n";
}
