// A received message, then one write.
//
// Writes that allocate first ask the buffer for the room they need: a proxy
// operation makes it (the buffer grows or moves), a container operation inside
// edit() in a build without exceptions checks it. A received compact message
// has no spare room anywhere, so an estimate that forgets a block shows as a
// refused write (out_of_storage below the maximum; before 2.2.0 a key inserted
// into the middle of a received map whose values hold strings), or without
// exceptions as an abort inside edit().
//
// Every write entry x elements with and without heads x the front, the middle,
// the end and an existing key x 1 to 40 elements x every storage:
//   - a proxy write below the maximum succeeds, and never fails with
//     out_of_storage whatever the maximum is;
//   - a write inside edit() succeeds when the scope was given the room, and
//     otherwise succeeds or records why, without an abort;
//   - a write that needs no block (an existing key, spare capacity) never
//     fails for want of room;
//   - a failed write changes nothing, and the buffer works again after
//     clear_error();
//   - the result is sent and received again.
// Built with exceptions on and off. Usage: [write] (its name; default all).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "support/received_ops.hpp"

#include <cstdlib>

using namespace received;

namespace {

int g_failures = 0;
void report(const std::string& what) {
    if (++g_failures <= 40) std::fprintf(stderr, "FAIL %s\n", what.c_str());
}

enum class Place { front, middle, back, present };
constexpr Place places[] = {Place::front, Place::middle, Place::back, Place::present};
const char* name_of(Place p) {
    switch (p) {
        case Place::front: return "front";
        case Place::middle: return "middle";
        case Place::back: return "back";
        default: return "present";
    }
}

// Keys 10, 20, ... and the key or position that goes to `place`.
std::uint32_t key_for(Place place, std::uint32_t n) {
    switch (place) {
        case Place::front: return 5;
        case Place::middle: return 10 * (n / 2) + 5;
        case Place::back: return 10 * n + 5;
        default: return 10 * ((n + 1) / 2);
    }
}
std::uint32_t index_for(Place place, std::uint32_t n) {
    switch (place) {
        case Place::front: return 0;
        case Place::back: return n;
        default: return n / 2;
    }
}

// A message whose containers hold n elements; only the containers `op`
// writes, so that no other slack hides a missing block.
Model model_for(Op op, std::uint32_t n, const Args& donor) {
    Model m;
    const std::string op_name = received::name_of(op);
    const auto starts = [&](const char* prefix) { return op_name.rfind(prefix, 0) == 0; };
    for (std::uint32_t i = 1; i <= n; ++i) {
        const auto& row = donor.donor_model->rows[(i + n) % donor.donor_model->rows.size()];
        if (starts("items")) m.items.emplace(10 * i, n % 2 ? row : ItemModel{});
        if (starts("by_name")) m.by_name.emplace(key_text(10 * i), i);
        if (starts("names")) m.names.emplace(10 * i, n % 2 ? row.name : "");
        if (starts("plain")) m.plain.emplace(10 * i, i);
        if (starts("words")) m.words.insert(key_text(10 * i));
        if (starts("ids")) m.ids.insert(10 * i);
        if (starts("rows")) m.rows.push_back(n % 2 ? row : ItemModel{});
        if (starts("table")) m.table.emplace(10 * i, n % 2 ? row : ItemModel{});
        if (starts("labels")) m.labels.emplace(key_text(10 * i), n % 2 ? row.name : "");
        if (starts("lines")) m.lines.push_back(n % 2 ? row.name : "");
        if (starts("numbers")) m.numbers.push_back(i);
    }
    if (starts("title")) m.title = std::string(n, 'q');
    return m;
}

bool out_of_room(xo::XErrc e) {
    return e == xo::XErrc::out_of_storage || e == xo::XErrc::borrowed || e == xo::XErrc::capacity_exceeded;
}

// The buffer holds `m`, and what it sends does.
void check_content(Buffer& b, const Model& m, const std::string& what) {
    if (const std::string d = differs(b, m); !d.empty()) return report(what + ": content differs in " + d);
    for (const bool compact : {true, false}) {
        auto wire = compact ? b.try_save_compact() : b.try_save_verified();
        if (!wire) return report(what + ": send refused: " + wire.error().message);
        xo::XReceiver<xo::XLink::from_client> rx(xo::maximum_capacity(std::size_t(16) << 20));
        auto again = rx.load<Root, xo::XCheck::full>(*wire);
        if (!again) return report(what + ": sent message refused: " + again.error().message);
        if (const std::string d = differs(*again, m); !d.empty()) return report(what + ": sent content differs in " + d);
    }
}

struct Case {
    Op op;
    std::uint32_t n;
    Place place;
    Args args;
    Model before, after;
    std::string wire;
    std::string what;
};

// Does the write need no block at all on a message without spare capacity?
bool needs_no_room(const Case& c) {
    if (c.place != Place::present) return false;
    switch (c.op) {
        case Op::items_try_emplace:
        case Op::items_try_emplace_value:
        case Op::items_subscript:
        case Op::by_name_try_emplace:
        case Op::by_name_subscript:
        case Op::by_name_insert_or_assign:
        case Op::names_try_emplace:
        case Op::names_try_emplace_value:
        case Op::names_subscript:
        case Op::table_try_emplace:
        case Op::table_try_emplace_value:
        case Op::table_subscript:
        case Op::labels_try_emplace:
        case Op::labels_subscript:
        case Op::plain_try_emplace:
        case Op::plain_subscript:
        case Op::plain_insert_or_assign:
        case Op::words_insert:
        case Op::ids_insert: return true;
        default: return false;
    }
}

xo::XResult<Buffer> receive(const Case& c, const Storage& storage, std::size_t maximum) {
    xo::XReceiver<xo::XLink::from_client> rx(storage.cap(maximum));
    return rx.load<Root, xo::XCheck::full>(c.wire);
}

void through_proxies(const Case& c, const Storage& storage) {
    const std::string what = c.what + ", proxy, " + storage.name;
    auto b = receive(c, storage, large_maximum);
    if (!b) return report(what + ": message refused: " + b.error().message);
    if (b->raw().storage_kind() != storage.kind) return report(what + ": another storage");
    apply(c.op, c.args, b->root());
    if (!b->ok()) return report(what + ": " + xo::to_string(b->error()));
    check_content(*b, c.after, what);
}

// The largest payload the write may use, from the message's size up: the
// write succeeds or reports capacity_exceeded.
void at_the_maximum(const Case& c, const Storage& storage) {
    const std::size_t used = c.wire.size();
    for (std::size_t extra = 0; extra <= 1024; extra = extra < 256 ? extra + 24 : extra + 128) {
        const std::string what = c.what + ", proxy, " + storage.name + ", maximum +" + std::to_string(extra);
        auto b = receive(c, storage, used + extra);
        if (!b) return report(what + ": message refused: " + b.error().message);
        apply(c.op, c.args, b->root());
        if (b->ok()) {
            if (const std::string d = differs(*b, c.after); !d.empty()) report(what + ": content differs in " + d);
            continue;
        }
        if (b->error() != xo::XErrc::capacity_exceeded) report(what + ": " + xo::to_string(b->error()));
        if (needs_no_room(c)) report(what + ": an existing key needs no room");
        b->clear_error();
        // An append of several runs may stop between two of them.
        if (c.op == Op::rows_append) continue;
        if (const std::string d = differs(*b, c.before); !d.empty()) report(what + ": a failed write changed " + d);
    }
}

void inside_edit(const Case& c, const Storage& storage, bool with_room) {
    const std::string what = c.what + (with_room ? ", edit with room, " : ", edit, ") + storage.name;
    auto b = receive(c, storage, large_maximum);
    if (!b) return report(what + ": message refused: " + b.error().message);
    const bool done = b->edit([&](Root& r) { apply(c.op, c.args, r); }, with_room ? std::size_t(64) << 10 : 0);
    if (done != b->ok()) return report(what + ": edit()'s result and ok() differ");
    if (done) return check_content(*b, c.after, what);
    if (with_room) return report(what + ": " + xo::to_string(b->error()));
    if (!out_of_room(b->error())) return report(what + ": " + xo::to_string(b->error()));
    if (needs_no_room(c)) return report(what + ": an existing key needs no room");
    b->clear_error();
    // Several operations: those before the failed one stay.
    if (c.op == Op::rows_append || c.op == Op::lines_append || c.op == Op::plain_insert_batch ||
        c.op == Op::ids_insert_batch)
        return;
    check_content(*b, c.before, what + ", failed");
}

} // namespace

int main(int argc, char** argv) {
    Donor donor;
    if (!donor.ok()) {
        std::fprintf(stderr, "test_received_mutation FAILED: the donor buffer\n");
        return 1;
    }
    long cases = 0;
    for (int o = 0; o < op_count; ++o) {
        const Op op = static_cast<Op>(o);
        if (argc > 1 && std::string(argv[1]) != received::name_of(op)) continue;
        for (std::uint32_t n = 1; n <= 40; ++n) {
            for (const Place place : places) {
                Case c;
                c.op = op;
                c.n = n;
                c.place = place;
                c.args = donor.args(n + static_cast<std::uint32_t>(place));
                c.args.key = key_for(place, n);
                c.args.index = index_for(place, n);
                c.args.count = 1 + n % 5u;
                c.args.text = std::string(n % 3u == 0 ? 4 : 7 * n, 'x');
                c.before = model_for(op, n, c.args);
                c.after = c.before;
                apply(op, c.args, c.after);
                c.wire = message_of(c.before);
                c.what = std::string(received::name_of(op)) + ", " + std::to_string(n) + " elements, " + name_of(place);
                if (c.wire.empty()) {
                    report(c.what + ": no message");
                    continue;
                }
                for (const auto& storage : storages) {
                    if (!edit_only(op)) through_proxies(c, storage);
                    inside_edit(c, storage, false);
                    inside_edit(c, storage, true);
                    ++cases;
                }
                if (!edit_only(op) && n % 4u == 1u)
                    for (const auto& storage : storages) at_the_maximum(c, storage);
            }
        }
    }
    if (cases == 0) report("no write of that name");
    if (g_failures != 0) {
        std::fprintf(stderr, "test_received_mutation FAILED: %d of %ld cases\n", g_failures, cases);
        return 1;
    }
    std::printf("test_received_mutation ok: %ld cases (%d writes)\n", cases, op_count);
    return 0;
}
