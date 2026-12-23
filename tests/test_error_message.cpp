// XBuffer::error_message(): the sentence behind a recorded failure.
//
//   - every common failure says what cannot be done and what to do instead,
//     the same with and without exceptions, through plain references in a pin
//     scope and through proxies;
//   - the sentence belongs to one buffer and one failure: another buffer, a
//     cleared failure, a buffer that took a dead one's control block, another
//     thread and a scope around the failing one never get it, but the
//     sentence of their own code;
//   - a refused save and a rolled-back transaction repeat it.
//
// And try_clone() and try_clone_into() return the failure of every storage
// operation, without exceptions too (they used to end the program).
//
// Built with and without exceptions (test_error_message_noexc).
#include "../xbuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

using namespace xbuffer;

struct ErrItem {
    std::int32_t id{};
    XString name;
};
XBUFFER_RECORD(ErrItem, id, name)
struct ErrRoot {
    XVector<ErrItem> items;
    XVector<std::int32_t> ints;
    XMap<std::int32_t, std::int32_t> map;
    XSet<double> keys;
};
XBUFFER_RECORD(ErrRoot, items, ints, map, keys)
XBUFFER_REGISTER_SCHEMA_NAME(ErrRoot, "test.ErrRoot")

namespace {
using Buffer = XBuffer<ErrRoot>;
constexpr const char* kLong = "a name longer than ten bytes";
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

int failures = 0;
void need(bool ok, const char* what, const char* detail = "") {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s %s\n", what, detail);
    ++failures;
}

bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// The buffer recorded `code`, and its message contains `part`, whole (an own
// sentence is kept up to 199 bytes).
void need_failure(const Buffer& b, XErrc code, std::string_view part, const char* what) {
    need(b.error() == code, what, to_string(b.error()));
    need(has(b.error_message(), part), what, b.error_message());
    need(std::string_view(b.error_message()).size() < 199, "the sentence was cut:", what);
}

// Fails in edit() with a sentence of its own (invalid_state).
void fail_local_record(Buffer& b) {
    need(!b.edit([](ErrRoot& r) {
        ErrItem local;
        local.id = 1;
        local.name = kLong;
        r.items.push_back(local);
    }), "a local record with a long name went into the buffer");
}
constexpr const char* kLocal = "emplace_back";
constexpr const char* kState = "present state";   // invalid_state's own sentence

void common_failures() {
    {
        auto b = Buffer::create();
        need(b.ok() && std::string_view(b.error_message()).empty(), "a message without a failure");
        fail_local_record(b);
        need_failure(b, XErrc::invalid_state, kLocal, "a local record");
        b.clear_error();
        need(std::string_view(b.error_message()).empty(), "a message after clear_error()");
        need(!b.edit([](ErrRoot& r) {
            XVector<std::int32_t> local;
            local.push_back(1);
            r.ints = local;
        }), "a local vector went into the buffer");
        need_failure(b, XErrc::invalid_state, kLocal, "a local vector");
    }
    {   // The maximum.
        auto fill = [](auto&& ints) {
            for (std::int32_t i = 0; i < 10000; ++i) ints.push_back(i);
        };
        auto b = Buffer::create(256, maximum_capacity(4096));
        need(!b.edit([&](ErrRoot& r) { fill(r.ints); }), "40,000 bytes under a maximum of 4,096");
        need_failure(b, XErrc::capacity_exceeded, "set_maximum_capacity", "the maximum in edit()");
        b.clear_error();
        fill(b.root().ints());
        need_failure(b, XErrc::capacity_exceeded, "set_maximum_capacity", "the maximum through a proxy");

        // A first size above it.
        const auto larger = Buffer::try_create(4096, maximum_capacity(3000));
        need(!larger && larger.error().code == XErrc::capacity_exceeded && has(larger.error().message, "initial size"),
             "an initial size of 4,096 under a maximum of 3,000:", larger ? "" : larger.error().message.c_str());

        // Storage that does not grow in a scope: the policy, a reservation.
        auto fixed = Buffer::create(256, maximum_capacity(1u << 20).with_growth(XGrowPolicy::Explicit));
        need(!fixed.edit([&](ErrRoot& r) { fill(r.ints); }), "an Explicit buffer grew in a scope");
        need_failure(fixed, XErrc::out_of_storage, "expected_growth", "Explicit in edit()");
        auto moving = Buffer::create(2u << 20, relocating());
        const std::size_t past = moving.raw().reservation_limit();
        need(!moving.edit([&](ErrRoot& r) { r.ints.reserve(past / sizeof(std::int32_t)); }),
             "a reservation grew past its end in a scope");
        need_failure(moving, XErrc::borrowed, "expected_growth", "a reservation's end in edit()");
        // The advice helps.
        fixed.clear_error();
        moving.clear_error();
        need(fixed.edit([&](ErrRoot& r) { fill(r.ints); }, 80000), "Explicit with expected_growth", fixed.error_message());
        need(moving.edit([&](ErrRoot& r) { r.ints.reserve(past / sizeof(std::int32_t)); }),
             "the refused scope again", moving.error_message());
    }
    {   // Two buffers.
        auto a = Buffer::create();
        auto b = Buffer::create();
        need(!a.edit([&](ErrRoot& r) { xbuffer::swap(r.ints, b.plain_root().ints); }), "swap across buffers");
        need_failure(a, XErrc::invalid_argument, "copy them instead", "swap across buffers");
    }
    {   // Proxies.
        auto b = Buffer::create();
        b.root().ints()[3] = 1;
        need_failure(b, XErrc::out_of_range, "size()", "an index past the end");
        b.clear_error();
        auto value = b.root().map()[7];
        b.root().map().erase(7);
        value = 1;
        need_failure(b, XErrc::out_of_range, "contains()", "a key that is gone");
        b.clear_error();
        auto old = b.root();
        b.reset();
        need(!old.ints().push_back(1), "a write through a stale proxy");
        need_failure(b, XErrc::stale, "root()", "a stale proxy");
        b.clear_error();
        need(!b.root().keys().insert(kNaN), "a NaN key through a proxy");
        need_failure(b, XErrc::invalid_argument, "NaN", "a NaN key through a proxy");
        b.clear_error();
        need(!b.edit([](ErrRoot& r) { r.keys.insert(kNaN); }), "a NaN key in edit()");
        need_failure(b, XErrc::invalid_argument, "NaN", "a NaN key in edit()");
        // The first failure stays.
        b.root().ints()[3] = 1;
        need_failure(b, XErrc::invalid_argument, "NaN", "a second failure replaced the first");
        // Refusals of the containers' own calls.
        b.clear_error();
        need(!b.edit([](ErrRoot& r) { r.ints.at(1000) = 1; }), "at() past the end");
        need_failure(b, XErrc::out_of_range, "XVector::at()", "at() past the end");
    }
#if !XBUFFER_NO_EXCEPTIONS
    {   // New content for more storage than the scope has (without exceptions
        // clone_into() has nobody to tell: the fatal handler).
        auto big = Buffer::create();
        need(big.edit([](ErrRoot& r) { r.ints.resize(100000); }), "400,000 bytes:", big.error_message());
        auto b = Buffer::create();
        need(!b.edit([&](ErrRoot&) { big.clone_into(b); }), "a clone past the scope's storage");
        need_failure(b, XErrc::borrowed, "after the scope", "clone_into() inside edit()");
    }
#endif
    {   // No root.
        Buffer b;
        need(!b.edit([](ErrRoot&) {}), "edit() of a buffer without a root");
        need_failure(b, XErrc::no_root, "reset()", "no root");
    }
}

void one_buffer_one_failure() {
    auto a = Buffer::create();
    fail_local_record(a);
    const std::string own = a.error_message();

    // A failure without a sentence of its own leaves a's alone; one with it
    // takes its place, and a says what its code means.
    auto b = Buffer::create();
    b.root().ints()[0] = 1;
    need(a.error_message() == own, "another buffer's failure took a's sentence:", a.error_message());
    need_failure(b, XErrc::out_of_range, "size()", "b's own");
    b.clear_error();
    fail_local_record(b);
    need(b.error_message() == own, "b's own sentence:", b.error_message());
    need_failure(a, XErrc::invalid_state, kState, "a after b failed the same way");

    // The sentence follows the content, not the object.
    Buffer moved = std::move(b);
    need(moved.error_message() == own, "after a move:", moved.error_message());
    need(b.ok() && std::string_view(b.error_message()).empty(), "a moved-from buffer has a message");

    // The same code again in the same buffer, without a sentence of its own.
    moved.clear_error();
    moved.raw().record_error(XErrc::invalid_state);
    need_failure(moved, XErrc::invalid_state, kState, "a later failure got the cleared one's sentence");
}

// One buffer at a time on one thread at a time, handed over by join().
void other_threads() {
    auto a = Buffer::create();
    fail_local_record(a);
    std::thread([&] { need_failure(a, XErrc::invalid_state, kState, "a on another thread"); }).join();
    need_failure(a, XErrc::invalid_state, kLocal, "a back on its thread");
    // The control block of a buffer that is gone serves the next one, whose
    // failure happens elsewhere.
    a = Buffer();
    auto b = Buffer::create();
    std::thread([&] { fail_local_record(b); }).join();
    need_failure(b, XErrc::invalid_state, kState, "b got the sentence of a buffer that is gone");
    // A cleared failure leaves no sentence for the next one, which happens
    // elsewhere with the same code.
    b.clear_error();
    fail_local_record(b);
    need_failure(b, XErrc::invalid_state, kLocal, "b on this thread");
    b.clear_error();
    std::thread([&] { fail_local_record(b); }).join();
    need_failure(b, XErrc::invalid_state, kState, "b got the sentence of a failure that was cleared");
    b.clear_error();
    need(!b.transact([&](XRef<ErrRoot>) { (void)b.edit([](ErrRoot&) {}); }), "edit() inside transact()");
    std::thread([&] { fail_local_record(b); }).join();
    need_failure(b, XErrc::invalid_state, kState, "b got the sentence of a failure that was rolled back");
}

// A failure in a scope around, or inside, another buffer's failing scope.
void nested_scopes() {
    auto outer = Buffer::create();
    auto inner = Buffer::create();
    need(!outer.edit([&](ErrRoot& r) {
        fail_local_record(inner);
        r.keys.insert(kNaN);
    }), "the outer scope failed after the inner one");
    need_failure(outer, XErrc::invalid_argument, "NaN", "outer, after inner");
    need_failure(inner, XErrc::invalid_state, kState, "inner, before outer");
#if XBUFFER_NO_EXCEPTIONS
    // Only here does f go on after the outer failure.
    outer.clear_error();
    inner.clear_error();
    need(!outer.edit([&](ErrRoot& r) {
        r.keys.insert(kNaN);
        fail_local_record(inner);
    }), "the outer scope failed before the inner one");
    need_failure(outer, XErrc::invalid_argument, "NaN", "outer, before inner");
    need_failure(inner, XErrc::invalid_state, kLocal, "inner, after outer");
#endif
}

void refused_saves_and_transactions() {
    auto b = Buffer::create();
    fail_local_record(b);
    const auto sent = b.try_save_verified();
    need(sent.code() == XErrc::invalid_state && has(sent.error().message, b.error_message()),
         "try_save_verified's message:", sent.error().message.c_str());
    const auto compact = b.try_save_compact();
    need(compact.code() == XErrc::invalid_state && has(compact.error().message, b.error_message()),
         "try_save_compact's message:", compact.error().message.c_str());
    b.clear_error();

    const XStatus index = b.transact([](XRef<ErrRoot> r) { r.ints()[3] = 1; });
    need(index.code() == XErrc::out_of_range && has(index.error().message, "size()"),
         "transact()'s message:", index.error().message.c_str());
    const XStatus nested = b.transact([&](XRef<ErrRoot>) { (void)b.edit([](ErrRoot&) {}); });
    need(nested.code() == XErrc::invalid_state && has(nested.error().message, "inside transact()"),
         "edit() inside transact():", nested.error().message.c_str());
    need(b.ok() && std::string_view(b.error_message()).empty(), "a message after a rollback");
}

#if !XBUFFER_NO_EXCEPTIONS
// An exception of the program's own: its text, cut at 199 bytes.
void own_exceptions() {
    auto b = Buffer::create();
    need(!b.edit([](ErrRoot&) { throw XException(XErrc::length_error, "party is full"); }), "edit() let an XException out");
    need(b.error() == XErrc::length_error && std::string_view(b.error_message()) == "party is full",
         "the program's own sentence:", b.error_message());
    b.clear_error();
    const std::string text(500, 'x');
    need(!b.root().batch([&](ErrRoot&) { throw XException(text); }), "batch() let an XException out");
    need(b.error() == XErrc::out_of_storage && b.error_message() == text.substr(0, 199), "a long sentence:", b.error_message());
    b.clear_error();
    need(!b.edit([](ErrRoot&) { throw std::bad_alloc(); }), "edit() let a bad_alloc out");
    need_failure(b, XErrc::host_allocation_failed, "host allocator", "a bad_alloc");
}

// A plain reference outside edit() on a buffer with the default growth: the
// text names the case, and what it advises works.
void plain_reference_outside_edit() {
    auto b = Buffer::create();
    const auto fill = [](ErrRoot& r) {
        for (std::int32_t i = 0; i < 10000; ++i) r.ints.push_back(i);
    };
    try {
        fill(b.plain_root());
        need(false, "40,000 bytes in the storage of 4,096");
    } catch (const XException& e) {
        need(e.code() == XErrc::out_of_storage, "a plain reference outside edit():", to_string(e.code()));
        need(has(e.what(), "a plain reference outside edit() cannot get more: write in edit(f)"), "the advice:", e.what());
    }
    need(b.edit(fill), "the same writes in edit()", b.error_message());
}
#endif
} // namespace

void failed_clones() {
    // Few used bytes in a large buffer: the copy has room, the growth to the
    // source's size after it does not.
    auto src = Buffer::create(4096, maximum_capacity(std::size_t(8) << 20));
    src.grow(std::size_t(5) << 20);
    src.root().ints().push_back(7);
    const std::string wire = src.save_verified();
    int failed = 0;
    for (const auto op : {detail::VmOperation::Reserve, detail::VmOperation::Enable, detail::VmOperation::Prepare}) {
        detail::fail_next_vm_operation(op);
        const auto copy = src.try_clone();
        detail::clear_vm_failures();
        need(copy.has_value() || copy.error().code == XErrc::out_of_storage, "try_clone()");
        auto dst = Buffer::create(4096, maximum_capacity(std::size_t(8) << 20));
        detail::fail_next_vm_operation(op);
        const XStatus into = src.try_clone_into(dst);
        detail::clear_vm_failures();
        need(into || into.code() == XErrc::out_of_storage, "try_clone_into()");
        failed += !copy.has_value() + !into;
        need(bool(src.try_clone_into(dst)) && dst.save_verified() == wire, "a clone after a failed one");
    }
    need(failed != 0 && src.save_verified() == wire, "no clone failed, or one changed its source");
}

int main() {
    common_failures();
    one_buffer_one_failure();
    other_threads();
    nested_scopes();
    refused_saves_and_transactions();
#if !XBUFFER_NO_EXCEPTIONS
    own_exceptions();
    plain_reference_outside_edit();
#endif
    failed_clones();
    if (failures != 0) return 1;
    std::puts("test_error_message: ok");
}
