// What the receive functions take, and what they say when they fail.
//
//   - A wire or delta may lie in any run of bytes: XBuffer::load and every
//     function of XReceiver take the same arguments, with the same result;
//   - a failure starts with the name of the function that was called and the
//     check it ran, never with one of the low-level interface
//     (XUntypedBuffer), whose own functions keep their texts;
//   - an XBuffer<T> that holds nothing says so when it is read, and names what
//     fills it;
//   - on a trusted link prepare() raises a maximum the sender outgrew, also
//     while another receive is open.
//
// Built with and without exceptions (tests/CMakeLists.txt).
#undef NDEBUG
#define XBUFFER_FORCE_FULL_CHECK 0
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "../xbuffer_receiver.hpp"
#include "../xbuffer_shared_delta.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace xbuffer;

struct ArgItem {
    std::int32_t id{};
    XString name;
};
XBUFFER_RECORD(ArgItem, id, name)
struct ArgRoot {
    std::int32_t n{};
    XString title;
    XVector<ArgItem> items;
    XVector<std::uint8_t> packed;
};
XBUFFER_RECORD(ArgRoot, n, title, items, packed)
XBUFFER_REGISTER_SCHEMA_NAME(ArgRoot, "test.ArgRoot")
struct ArgOther {
    std::int32_t n{};
};
XBUFFER_RECORD(ArgOther, n)
XBUFFER_REGISTER_SCHEMA_NAME(ArgOther, "test.ArgOther")

namespace {
using Trusted = XReceiver<XLink::from_server>;
using Uplink = XReceiver<XLink::from_client>;
using Bytes = std::span<const std::byte>;
constexpr std::size_t kMax = std::size_t(1) << 20;
constexpr std::size_t kMagicLow = XBUFFER_DETAIL_BIG_ENDIAN ? 7 : 0;  // the magic's low byte (a save is in host order)

int failures = 0;
void need(bool ok, const std::string& what, std::string_view detail = "") {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s: %.*s\n", what.c_str(), int(detail.size()), detail.data());
    ++failures;
}

XBuffer<ArgRoot> make(std::int32_t n, int items = 3) {
    auto b = XBuffer<ArgRoot>::create(4096, maximum_capacity(std::size_t(1) << 24));
    need(b.edit([&](ArgRoot& r) {
        r.n = n;
        r.title = "a title longer than ten bytes";
        for (int i = 0; i < items; ++i) {
            auto& item = r.items.emplace_back();
            item.id = i;
            item.name = "an item with a longer name";
        }
    }), "edit()");
    return b;
}
bool holds(const XBuffer<ArgRoot>& b, std::int32_t n) {
    return b.has_root() && b.read([&](const ArgRoot& r) { return r.n == n && r.items.size() == 3; });
}

// ---- Arguments -----------------------------------------------------------

struct Target {  // apply_sync: only the arguments are looked at
    using tables = std::tuple<ArgOther>;
    template <unsigned K> static constexpr bool keyed = false;
    ArgOther root;
    template <unsigned K> std::int64_t find(std::uint32_t id) { return id == 0 ? 0 : -1; }
    template <unsigned K> ArgOther& record(std::int64_t) { return root; }
};
struct MessageOfBytes {
    std::string text;
    operator Bytes() const { return std::as_bytes(std::span(text)); }
};
struct MessageOfText {
    std::string text;
    operator std::string_view() const { return text; }
};

// Every function takes `Arg`; apply_sync has the overload set of the others.
template <class Arg>
constexpr bool taken = requires(const Trusted& view_of, Trusted& rx, XBuffer<ArgRoot>& dst, XDeltaCursor& cursor,
                                xsync::XSyncCursor& sync, Target& target, Arg&& arg) {
    view_of.view<ArgRoot>(arg);
    rx.load<ArgRoot>(arg);
    rx.load_untyped<ArgRoot>(arg);
    rx.reload(dst, arg);
    rx.reload<ArgRoot>(dst.raw(), arg);
    rx.apply_delta(dst, arg, cursor);
    rx.apply_delta<ArgRoot>(dst.raw(), arg, cursor);
    rx.apply_sync(arg, sync, target);
    XBuffer<ArgRoot>::load(arg);
    XBuffer<ArgRoot>::try_load(arg);
};
// Wider elements are no bytes.
static_assert(!taken<std::vector<std::int32_t>&> && !taken<std::u16string&> && !taken<int>);
static_assert(taken<std::string&> && taken<const std::string&> && taken<std::string_view> && taken<Bytes>);

// `wire` holds n = 7, `delta` takes a replica of it to n = 8.
template <class Arg>
void accepts(const char* name, const Arg& wire, const Arg& delta, const std::string& key) {
    static_assert(taken<const Arg&>);
    const auto say = [&](const char* function) { return std::string(function) + " of " + name; };
    Trusted rx(maximum_capacity(kMax));
    Uplink up(maximum_capacity(kMax));

    const auto seen = std::as_const(rx).template view<ArgRoot>(wire);
    need(seen && seen->root().n == 7, say("view"));
    const auto checked = std::as_const(up).template view<ArgRoot, XCheck::bounds>(wire);
    need(checked && checked->root().n == 7, say("view<bounds>"));

    auto loaded = rx.template load<ArgRoot>(wire);
    need(loaded && holds(*loaded, 7), say("load"));
    auto full = up.template load<ArgRoot, XCheck::full>(wire);
    need(full && holds(*full, 7), say("load<full>"));
    auto untyped = rx.template load_untyped<ArgRoot>(wire);
    need(untyped && untyped->template root<ArgRoot>().n == 7, say("load_untyped"));
    auto tried = XBuffer<ArgRoot>::try_load(wire);
    need(tried && holds(*tried, 7), say("XBuffer::try_load"));
    need(holds(XBuffer<ArgRoot>::load(wire), 7), say("XBuffer::load"));

    XBuffer<ArgRoot> dst;
    need(rx.reload(dst, wire) && holds(dst, 7), say("reload"));
    need(up.template reload<XCheck::full>(dst, wire) && holds(dst, 7), say("reload<full>"));
    need(rx.template reload<ArgRoot>(dst.raw(), wire) && holds(dst, 7), say("reload of a raw buffer"));

    XDeltaCursor cursor;
    XBuffer<ArgRoot> replica;
    need(bool(rx.apply_delta(replica, key, cursor)), say("the key delta before apply_delta"));
    need(rx.apply_delta(replica, delta, cursor) && holds(replica, 8), say("apply_delta"));
    XDeltaCursor raw_cursor;
    XBuffer<ArgRoot> raw;
    need(bool(rx.template apply_delta<ArgRoot, XCheck::full>(raw.raw(), key, raw_cursor)),
         say("the key delta before apply_delta<full>"));
    need(rx.template apply_delta<ArgRoot, XCheck::full>(raw.raw(), delta, raw_cursor) && holds(raw, 8),
         say("apply_delta<full> of a raw buffer"));
}

template <class V>
V copied(const std::string& bytes) {
    V out;
    out.resize(bytes.size());
    std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
}
template <class E>
struct Packet {  // a fixed receive buffer
    alignas(16) std::array<E, 1024> bytes{};
};

void arguments() {
    auto source = make(7);
    XDeltaBaseline baseline;
    const std::string key = source.save_delta(baseline);
    const std::string wire = source.save_verified(XSaveOptions{XWireEmission::dense});  // a view needs a dense wire
    need(source.edit([](ArgRoot& r) { r.n = 8; }), "edit()");
    const std::string delta = source.save_delta(baseline);

    accepts("std::string", wire, delta, key);
    accepts("std::string_view", std::string_view(wire), std::string_view(delta), key);
    const auto chars = copied<std::vector<char>>(wire), delta_chars = copied<std::vector<char>>(delta);
    accepts("std::vector<char>", chars, delta_chars, key);
    accepts("std::span<const char>", std::span(chars), std::span(delta_chars), key);
    const auto octets = copied<std::vector<std::uint8_t>>(wire), delta_octets = copied<std::vector<std::uint8_t>>(delta);
    accepts("std::vector<std::uint8_t>", octets, delta_octets, key);
    accepts("std::span<const std::uint8_t>", std::span(octets), std::span(delta_octets), key);
    const auto bytes = copied<std::vector<std::byte>>(wire), delta_bytes = copied<std::vector<std::byte>>(delta);
    accepts("std::vector<std::byte>", bytes, delta_bytes, key);
    accepts("std::span<const std::byte>", Bytes(bytes), Bytes(delta_bytes), key);
    accepts("a type that converts to a span", MessageOfBytes{wire}, MessageOfBytes{delta}, key);
    accepts("a type that converts to a string_view", MessageOfText{wire}, MessageOfText{delta}, key);

    // {pointer, size} and {first, last}, as a socket hands them over.
    Trusted rx(maximum_capacity(kMax));
    XBuffer<ArgRoot> dst;
    const std::uint8_t* const first = octets.data();
    need(rx.reload(dst, {first, octets.size()}) && holds(dst, 7), "reload of {uint8_t*, size}");
    need(rx.reload(dst, {wire.data(), wire.size()}) && holds(dst, 7), "reload of {char*, size}");
    need(rx.reload(dst, {bytes.data(), bytes.size()}) && holds(dst, 7), "reload of {byte*, size}");
    need(rx.reload(dst, {first, first + octets.size()}) && holds(dst, 7), "reload of {first, last}");
    const auto seen = rx.view<ArgRoot>({bytes.data(), bytes.size()});
    need(seen && seen->root().n == 7, "view of {byte*, size}");
    auto loaded = rx.load<ArgRoot>({first, octets.size()});
    need(loaded && holds(*loaded, 7), "load of {uint8_t*, size}");

    // An array is taken whole: a shorter wire in it needs its size.
    static_assert(taken<const std::array<char, 1024>&> && taken<const std::array<std::uint8_t, 1024>&>);
    Packet<std::uint8_t> packet;
    need(wire.size() <= packet.bytes.size(), "the wire fits the packet");
    std::memcpy(packet.bytes.data(), wire.data(), std::min(wire.size(), packet.bytes.size()));
    need(rx.reload(dst, std::span(packet.bytes).first(wire.size())) && holds(dst, 7), "reload of part of an array");
    const auto whole = rx.reload(dst, packet.bytes);
    need(!whole && whole.code() == XErrc::size_mismatch, "reload of a longer array");

    // A wire kept inside another message.
    XBuffer<ArgRoot> outer = make(1);
    need(outer.edit([&](ArgRoot& r) { r.packed.assign(octets.begin(), octets.end()); }), "edit()");
    outer.read([&](const ArgRoot& r) { need(rx.reload(dst, r.packed) && holds(dst, 7), "reload of an XVector<uint8_t>"); });

    // The borrowed wire of another buffer.
    const auto borrowed = source.borrow_wire(XSaveOptions{XWireEmission::dense});
    if (borrowed) need(rx.reload(dst, *borrowed) && holds(dst, 8), "reload of a borrowed wire");
}

// ---- Failures ------------------------------------------------------------

bool starts(std::string_view text, std::string_view with) { return text.substr(0, with.size()) == with; }

template <class Result>
void fails(const Result& result, XErrc code, std::string_view function, const std::string& what) {
    need(!result, what + " is refused");
    if (result) return;
    const std::string_view text = result.error().message;
    need(result.error().code == code, what, to_string(result.error().code));
    need(starts(text, function) && starts(text.substr(std::min(function.size(), text.size())), "(): "), what, text);
    for (const char* low : {"verified", "make<T>"}) need(text.find(low) == std::string_view::npos, what, text);
}

template <XCheck C, class Receiver>
void names(Receiver rx, const std::string& wire, const std::string& key, const std::string& next) {
    const std::string mode = C == XCheck::full ? "full" : "admit";
    const auto name = [&](const char* function) { return "XReceiver::" + std::string(function) + "<T, " + mode + ">"; };
    std::string magic = wire, cut = wire.substr(0, wire.size() - 8);
    magic[kMagicLow] = 'Y';
    const std::string other = [] {
        auto b = XBuffer<ArgOther>::create(4096, maximum_capacity(kMax));
        return b.save_verified();
    }();
    const std::array<std::pair<const std::string*, XErrc>, 3> bad{{
        {&magic, XErrc::bad_magic}, {&cut, XErrc::size_mismatch}, {&other, XErrc::root_type_mismatch}}};

    XBuffer<ArgRoot> dst;
    for (const auto& [bytes, code] : bad) {
        const std::string what = mode + " " + to_string(code);
        fails(rx.template load<ArgRoot, C>(*bytes), code, name("load"), "load " + what);
        fails(rx.template load_untyped<ArgRoot, C>(*bytes), code, name("load"), "load_untyped " + what);
        // Into a buffer without storage, and into one with content.
        dst = XBuffer<ArgRoot>();
        fails(rx.template reload<C>(dst, *bytes), code, name("reload"), "first reload " + what);
        need(bool(rx.template reload<C>(dst, wire)), "the good wire is received");
        fails(rx.template reload<C>(dst, *bytes), code, name("reload"), "reload " + what);
        need(!dst.has_root(), "a failed reload leaves the buffer empty");

        const auto room = rx.template prepare<C>(dst, bytes->size());
        need(bool(room), "prepare");
        if (!room) continue;
        std::memcpy(room->data(), bytes->data(), bytes->size());
        fails(rx.template commit<C>(dst, bytes->size()), code, "XReceiver::commit<T>", "commit " + what);
    }
    fails(rx.template load<ArgRoot, C>(std::string()), XErrc::bad_magic, name("load"), "load of nothing, " + mode);

    if constexpr (Receiver::link != XLink::from_client) {
        XDeltaCursor cursor;
        XBuffer<ArgRoot> replica;
        const auto apply = name("apply_delta");
        fails(rx.template apply_delta<C>(replica, wire, cursor), XErrc::bad_magic, apply, "a wire as a delta, " + mode);
        fails(rx.template apply_delta<C>(replica, next, cursor), XErrc::delta_base_mismatch, apply, "a delta first, " + mode);
        need(bool(rx.template apply_delta<C>(replica, key, cursor)), "the key delta");
        need(bool(rx.template apply_delta<C>(replica, next, cursor)), "the next delta");
        fails(rx.template apply_delta<C>(replica, next, cursor), XErrc::delta_base_mismatch, apply, "a delta twice, " + mode);
    }
}

void failure_names() {
    auto source = make(7);
    XDeltaBaseline baseline;
    const std::string key = source.save_delta(baseline);
    const std::string wire = source.save_verified();
    need(source.edit([](ArgRoot& r) { r.n = 8; }), "edit()");
    const std::string next = source.save_delta(baseline);
    names<XCheck::admit>(Trusted(maximum_capacity(kMax)), wire, key, next);
    names<XCheck::full>(Trusted(maximum_capacity(kMax)), wire, key, next);
    names<XCheck::full>(Uplink(maximum_capacity(kMax)), wire, key, next);

    // A wire above the maximum, where the maximum is a guard: the text says
    // what to pass, under a name both interfaces have.
    const std::string large = make(7, 2000).save_verified();
    Uplink small(maximum_capacity(4096));
    const auto over = small.load<ArgRoot, XCheck::full>(large);
    fails(over, XErrc::capacity_exceeded, "XReceiver::load<T, full>", "load above the maximum");
    if (!over) need(over.error().message.find("XUntypedBuffer") == std::string::npos, "the maximum's text", over.error().message);

    std::string magic = wire;
    magic[kMagicLow] = 'Y';
    fails(XBuffer<ArgRoot>::try_load(magic), XErrc::bad_magic, "XBuffer<T>::try_load", "XBuffer::try_load");
#if !XBUFFER_NO_EXCEPTIONS
    try {
        (void)XBuffer<ArgRoot>::load(magic);
        need(false, "XBuffer::load throws");
    } catch (const XException& e) {
        need(e.code() == XErrc::bad_magic && starts(e.what(), "XBuffer<T>::load(): "), "XBuffer::load", e.what());
    }
#endif

    // The low-level interface keeps its own names.
    const auto low = [&](const auto& result, std::string_view text) {
        need(!result && result.error().message == text, "the low-level text", result ? "" : result.error().message);
    };
    low(XUntypedBuffer::try_load_verified<ArgRoot>(magic), "load_verified<T>(): not an XBuffer wire (bad magic)");
    auto raw = XUntypedBuffer::create<ArgRoot>(4096, maximum_capacity(kMax));
    low(raw.try_reload_verified<ArgRoot>(magic), "reload_verified<T>(): not an XBuffer wire (bad magic)");
    XDeltaCursor cursor;
    low(raw.try_apply_delta_verified<ArgRoot>(magic, cursor), "apply_delta_verified<T>(): not an XBuffer delta (bad magic)");
}

// ---- Another kind of message ---------------------------------------------

// A function that gets another kind of message, or nothing, says which
// function takes it. The code stays the one of bytes it does not know.
template <XCheck C, class Receiver>
void another_kind(Receiver rx, const std::string& wire, const std::string& delta, const std::string& shared) {
    const auto says = [](const auto& result, XErrc code, std::string_view part, const char* what) {
        need(!result, what, "is refused");
        if (result) return;
        need(result.error().code == code, what, to_string(result.error().code));
        need(result.error().message.find(part) != std::string::npos, what, result.error().message);
    };
    const std::string none, unknown = "{\"json\": \"some text that is no message\"}";
    const std::string_view plain = "(bad magic)";
    const auto ends = [&](const auto& result, const char* what) {
        need(!result && result.error().message.ends_with(plain), what, result ? "" : result.error().message);
    };
    XBuffer<ArgRoot> dst;
    says(rx.template load<ArgRoot, C>(delta), XErrc::bad_magic, "this is a delta, use apply_delta", "load of a delta");
    says(rx.template load<ArgRoot, C>(shared), XErrc::bad_magic, "this is a shared delta, use apply_sync", "load of a shared delta");
    says(rx.template load<ArgRoot, C>(none), XErrc::bad_magic, "the input is empty", "load of nothing");
    ends(rx.template load<ArgRoot, C>(unknown), "load of text");
    ends(rx.template load<ArgRoot, C>(std::string("X")), "load of one byte");
    says(rx.template reload<C>(dst, delta), XErrc::bad_magic, "this is a delta, use apply_delta", "reload of a delta");
    says(rx.template reload<C>(dst, none), XErrc::bad_magic, "the input is empty", "reload of nothing");
    says(XBuffer<ArgRoot>::try_load(delta), XErrc::bad_magic, "this is a delta, use apply_delta", "try_load of a delta");

    if constexpr (Receiver::link != XLink::from_client) {
        XDeltaCursor cursor;
        says(rx.template apply_delta<C>(dst, wire, cursor), XErrc::bad_magic, "this is a whole message, use reload or load", "a whole message as a delta");
        says(rx.template apply_delta<C>(dst, shared, cursor), XErrc::bad_magic, "this is a shared delta, use apply_sync", "a shared delta as a delta");
        says(rx.template apply_delta<C>(dst, none, cursor), XErrc::bad_magic, "the input is empty", "nothing as a delta");
        ends(rx.template apply_delta<C>(dst, unknown, cursor), "text as a delta");
        ends(rx.template apply_delta<C>(dst, std::string("X"), cursor), "one byte as a delta");

        xsync::XSyncCursor sync;
        Target target;
        says(rx.template apply_sync<C>(delta, sync, target), XErrc::bad_magic, "a delta of one buffer, use apply_delta", "a delta as a shared delta");
        says(rx.template apply_sync<C>(wire, sync, target), XErrc::bad_magic, "a whole message, use reload or load", "a whole message as a shared delta");
        says(rx.template apply_sync<C>(none, sync, target), XErrc::truncated, "the message is empty", "nothing as a shared delta");
        says(rx.template apply_sync<C>(std::string("X"), sync, target), XErrc::truncated, "shorter than its head", "one byte as a shared delta");
        says(rx.template apply_sync<C>(unknown, sync, target), XErrc::bad_magic, "not an XS message", "text as a shared delta");
    }
}

void names_the_right_function() {
    auto source = make(7);
    XDeltaBaseline baseline;
    std::string wire = source.save_verified();
#if XBUFFER_DETAIL_BIG_ENDIAN
    // A save is in host order; what travels is little-endian, as a delta is.
    need(bool(xbuffer::portable::to_wire<ArgRoot>(wire)), "a whole message", "to_wire");
#endif
    const std::string delta = source.save_delta(baseline);
    const std::string shared = std::string("XS\x02\x01", 4) + std::string(40, '\0');
    another_kind<XCheck::admit>(Trusted(maximum_capacity(kMax)), wire, delta, shared);
    another_kind<XCheck::full>(Trusted(maximum_capacity(kMax)), wire, delta, shared);
    another_kind<XCheck::full>(Uplink(maximum_capacity(kMax)), wire, delta, shared);
#if !XBUFFER_DETAIL_BIG_ENDIAN
    // A view reads the bytes in place.
    alignas(8) std::array<std::byte, 64> bytes{};
    std::memcpy(bytes.data(), delta.data(), std::min(bytes.size(), delta.size()));
    const auto view = Trusted(maximum_capacity(kMax)).view<ArgRoot>(std::span<const std::byte>(bytes));
    need(!view && view.error().message.find("this is a delta, use apply_delta") != std::string::npos, "view of a delta",
         view ? "" : view.error().message);
#endif
}

// ---- Nothing received yet ------------------------------------------------

void says_nothing_received(std::string_view text, const char* what) {
    for (const char* part : {"nothing was created or received in it yet", "XReceiver", "create()"})
        need(text.find(part) != std::string_view::npos, what, text);
    need(text.find("make<T>") == std::string_view::npos, what, text);
}

#if !XBUFFER_NO_EXCEPTIONS
template <class F>
void throws_nothing_received(F&& f, const char* what) {
    try {
        f();
        need(false, what, "no exception");
    } catch (const XException& e) {
        need(e.code() == XErrc::no_root, what, to_string(e.code()));
        says_nothing_received(e.what(), what);
    }
}
#endif

void nothing_received() {
    Trusted rx(maximum_capacity(kMax));
    XBuffer<ArgRoot> never;
    XBuffer<ArgRoot> failed = make(1);
    need(!rx.reload(failed, std::string("not a wire")), "a bad wire is refused");
    XBuffer<ArgRoot> open;
    need(bool(rx.prepare(open, 256)), "prepare");
    for (XBuffer<ArgRoot>* b : {&never, &failed, &open}) {
        need(!b->has_root(), "no root");
        need(!b->edit([](ArgRoot& r) { r.n = 1; }) && b->error() == XErrc::no_root, "edit of an empty buffer");
        says_nothing_received(b->error_message(), "edit of an empty buffer");
        b->clear_error();
#if !XBUFFER_NO_EXCEPTIONS
        throws_nothing_received([&] { (void)b->read([](const ArgRoot& r) { return r.n; }); }, "read");
        throws_nothing_received([&] { (void)std::as_const(*b).read([](const ArgRoot& r) { return r.n; }); }, "const read");
        throws_nothing_received([&] { (void)b->plain_root(); }, "plain_root");
        throws_nothing_received([&] { (void)std::as_const(*b).plain_root(); }, "const plain_root");
#endif
    }
#if !XBUFFER_NO_EXCEPTIONS
    // The low-level interface: its own sentence, its own function.
    try {
        XUntypedBuffer raw;
        (void)raw.root<ArgRoot>();
        need(false, "root<T>() throws");
    } catch (const XException& e) {
        need(std::string_view(e.what()).find("Call make<T>() first") != std::string_view::npos, "root<T>()", e.what());
    }
    // A buffer that holds something else is not an empty one.
    try {
        XBuffer<ArgRoot> b = make(1);
        (void)b.raw().reset<ArgOther>();
        (void)b.plain_root();
        need(false, "plain_root of another type throws");
    } catch (const XException& e) {
        need(e.code() == XErrc::schema_mismatch, "plain_root of another type", e.what());
    }
#endif
}

// ---- prepare() past the maximum ------------------------------------------

void prepare_raises() {
    const std::string wire = make(7).save_verified();
    const std::string large = make(9, 2000).save_verified();
    Trusted rx(maximum_capacity(4096));
    need(large.size() > 4096, "the large wire is above the maximum");
    const auto receive = [&](XBuffer<ArgRoot>& dst, const std::string& bytes) {
        const auto room = rx.prepare(dst, bytes.size());
        if (!room || room->size() != bytes.size()) return false;
        std::memcpy(room->data(), bytes.data(), bytes.size());
        return bool(rx.commit(dst, bytes.size()));
    };

    XBuffer<ArgRoot> fresh;
    need(receive(fresh, large) && fresh.read([](const ArgRoot& r) { return r.items.size() == 2000; }), "a fresh buffer");
    XBuffer<ArgRoot> held = XBuffer<ArgRoot>::create(1024, maximum_capacity(4096));
    need(receive(held, large) && held.maximum_capacity() >= large.size(), "a buffer with content");
    XBuffer<ArgRoot> open = XBuffer<ArgRoot>::create(1024, maximum_capacity(4096));
    need(bool(rx.prepare(open, wire.size())), "a receive that does not finish");
    need(receive(open, large) && open.maximum_capacity() >= large.size(), "a buffer with an open receive");

    // More than a payload can hold: refused, and the maximum is the old one.
    XBuffer<ArgRoot> kept = XBuffer<ArgRoot>::create(1024, maximum_capacity(4096));
    const std::size_t own = kept.maximum_capacity();
    const auto refused = rx.prepare(kept, std::size_t(-1) / 2);
    need(!refused && refused.code() == XErrc::capacity_exceeded, "prepare() past the format limit");
    need(kept.maximum_capacity() == own, "the maximum after a refused prepare()");
    need(receive(kept, wire) && holds(kept, 7), "a receive after a refused one");

    // From a client the maximum is a guard.
    Uplink up(maximum_capacity(4096));
    XBuffer<ArgRoot> guarded = XBuffer<ArgRoot>::create(1024, maximum_capacity(4096));
    const auto over = up.prepare<XCheck::full>(guarded, large.size());
    need(!over && over.code() == XErrc::capacity_exceeded, "prepare() above a client's maximum");
}
} // namespace

int main() {
    arguments();
    failure_names();
    names_the_right_function();
    nothing_received();
    prepare_raises();
    if (failures) return 1;
    std::puts("receive arguments: all pass");
    return 0;
}
