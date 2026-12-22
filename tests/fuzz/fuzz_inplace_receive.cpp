// libFuzzer target for XReceiver::prepare() / commit(): any bytes received in
// place, against reload() of the same bytes into an equal buffer.
//
// The first byte picks the destination's storage (bits 0-2) and what it held
// before (bits 3-4), the second what happens between an abandoned prepare()
// and the real one (bits 0-2) and how much more room than the wire is asked
// for (bits 3-7); the rest is the wire. Checked:
//   - commit<full> accepts exactly what reload<full> accepts, with the same
//     code; commit<admit> agrees with reload<admit> in the same way (what
//     only admit accepts is not read);
//   - an accepted receive holds reload's bytes, length and free blocks, reads
//     zero past them, and stays equal under the same edits (its values: a
//     buffer of which half is free is laid out again when its storage has to
//     grow, and the two storages may differ in room);
//   - after a refused one the buffer has no root, and once reset and edited it
//     is a new buffer's equal: none of the refused bytes come back;
//   - either way the next receive into the same storage is exact.
// Entries called while the bytes are not yet committed must refuse; reading
// them would be caught here as a crash (ASan) or a wrong answer.
//
// Seeds: fuzz_inplace_receive_replay --write-seeds <dir>.
#include "v2_fuzz_core.hpp"

#include <array>

namespace {
using xo::XErrc;
using xo::XGrowPolicy;
using Peer = xo::XReceiver<xo::XLink::server_peer>;

xo::MaximumCapacity storage_of(unsigned kind) {
    switch (kind) {
        case 0: return xo::maximum_capacity(16320).with_growth(XGrowPolicy::Automatic);
        case 1: return xo::maximum_capacity(16320);
        case 2: case 6: return xo::maximum_capacity(kLimit);
        case 3: return xo::maximum_capacity(kLimit).with_growth(XGrowPolicy::Automatic);
        case 4: return xo::maximum_capacity(kLimit).with_storage(xo::XStorage::Pinned);
        default: return xo::relocating(kLimit);
    }
}

const std::string& fixed_wire() {
    static const std::string wire = [] {
        auto b = Buffer::create(4096);
        b.root().epoch() = 77;
        b.root().title() = "a message that is always accepted";
        b.root().keys().insert(5u);
        return b.save_verified();
    }();
    return wire;
}

std::string dense_save(Buffer& b) {
    auto out = b.try_save_verified(xo::XSaveOptions{xo::XWireEmission::dense});
    if (!out) fail("a dense save of a buffer with a root failed");
    return std::move(*out);
}

// The same image, spare room included, or, when only one of the two was laid
// out again (another length or number of free blocks), the same values.
bool same_content(Buffer& a, Buffer& b) {
    if (a.raw().arena()->used_end == b.raw().arena()->used_end &&
        a.raw().free_region_count() == b.raw().free_region_count())
        return dense_save(a) == dense_save(b);
    return a.save_compact() == b.save_compact();
}

// prepare(room), the bytes, garbage up to `room`, commit().
template <xo::XCheck C>
xo::XStatus receive(Peer& rx, Buffer& dst, const std::string& wire, std::size_t room) {
    auto space = rx.prepare<C>(dst, room);
    if (!space) return space.error();
    if (space->size() != room || reinterpret_cast<std::uintptr_t>(space->data()) % 8 != 0) fail("prepare(): size or alignment");
    std::memset(space->data(), 0xab, room);
    if (!wire.empty()) std::memcpy(space->data(), wire.data(), wire.size());
    if (dst.has_root()) fail("a root before commit()");
    return rx.commit<C>(dst, wire.size());
}

// The bytes of a receive that is given up, and what a caller may do then.
void abandon(Peer& rx, Buffer& dst, const std::string& wire, unsigned action) {
    if (action == 0) return;
    const std::size_t room = std::min<std::size_t>(std::max<std::size_t>(wire.size(), 48), 12000);
    auto space = rx.prepare(dst, room);
    if (!space) fail("prepare() of an abandoned receive");
    std::memset(space->data(), 0xab, room);
    std::memcpy(space->data(), wire.data(), std::min(room, wire.size()));
    if (dst.has_root()) fail("a root before commit()");
    switch (action) {
        case 1: if (dst.try_save_verified() || dst.try_clone()) fail("received bytes were sent before commit()"); break;
        case 2: dst.shrink_to_fit(); (void)dst.reclaim_tail_pages(); break;
        case 3: { Buffer moved(std::move(dst)); dst = std::move(moved); break; }
        case 4: if (dst.edit([](fz::Root&) { fail("edit() ran before commit()"); })) fail("edit() before commit()"); break;
        case 5: dst.reset(); if (!dst.has_root()) fail("reset() of a waiting buffer"); break;
        case 6: if (dst.root().valid()) fail("a live proxy before commit()"); dst.root().epoch() = 3; break;
        default: if (dst.grow(100) || dst.raw().arena()) fail("a waiting buffer has a length"); break;
    }
}

bool mutate(Buffer& b, std::mt19937_64 rng) {
    if (b.raw().make_room(16384) != XErrc::ok) return false;
    const bool ok = b.edit([&](fz::Root& r) {
        mutate_valid(r, rng);
        // Room nobody writes: it must not show what the storage held.
        r.title.reserve(100 + rng() % 200);
        r.items.reserve(r.items.size() + 4);
    });
    if (!ok) b.clear_error();
    return ok;
}

void need_zero_tail(Buffer& b) {
    const char* const p = b.raw().data();
    for (std::size_t i = b.raw().arena()->used_end; i < b.get_size(); ++i)
        if (p[i] != 0) fail("a nonzero byte past the content");
}

void check(const std::uint8_t* data, std::size_t size) {
    const unsigned kind = data[0] & 7u, before = (data[0] >> 3) & 3u, action = data[1] & 7u;
    const std::size_t extra = std::array<std::size_t, 8>{0, 0, 8, 64, 1, 4096, 40000, 7}[(data[1] >> 3) & 7u] * (1 + (data[1] >> 6));
    const std::string wire(reinterpret_cast<const char*>(data) + 2, size - 2);
    std::uint64_t seed = 0xcbf29ce484222325ull;
    for (std::size_t i = 0; i < size; ++i) seed = (seed ^ data[i]) * 0x100000001b3ull;
    const std::mt19937_64 rng(seed);

    const auto cap = storage_of(kind);
    Peer rx(cap);
    auto destination = [&] {
        if (kind >= 6) return Buffer{};
        auto b = Buffer::create(before == 0 ? 1024 : 9000, cap);
        if (before == 1) b.root().title() = std::string(6000, 't');
        if (before == 2) { b.root().title() = std::string(6000, 't'); b.reset(); }
        if (before == 3 && !rx.reload(b, fixed_wire())) fail("the fixed wire was refused");
        return b;
    };

    Buffer in_place = destination(), reloaded = destination();
    abandon(rx, in_place, wire, action);
    const auto a = receive<xo::XCheck::full>(rx, in_place, wire, wire.size() + extra);
    const auto b = rx.reload<xo::XCheck::full>(reloaded, wire);
    outcome_add("P", bool(a), a ? std::string() : std::string(xo::to_string(a.error().code)));
    const bool too_large = wire.size() + extra > cap.value;
    if (!too_large) {
        if (bool(a) != bool(b)) fail("commit() and reload() disagree");
        if (!a && a.error().code != b.error().code)
            fail(std::string("commit(): ") + xo::to_string(a.error().code) + ", reload(): " + xo::to_string(b.error().code));
    } else if (a || a.error().code != XErrc::capacity_exceeded) {
        fail("prepare() past the maximum");
    }

    if (a) {
        if (!in_place.has_root() || !in_place.ok()) fail("no root after commit()");
        if (in_place.get_size() != reloaded.get_size() ||
            std::memcmp(in_place.raw().data(), reloaded.raw().data(), in_place.get_size()) != 0 ||
            in_place.raw().free_region_count() != reloaded.raw().free_region_count())
            fail("commit() holds other bytes than reload()");
        need_zero_tail(in_place);
        if (mutate(in_place, rng) && mutate(reloaded, rng)) {
            if (!same_content(in_place, reloaded)) fail("the receives differ after the same edits");
            need_zero_tail(in_place);
            auto again = Buffer::try_load(dense_save(in_place));
            if (!again) fail("an edited receive sends a refused wire");
        }
    } else {
        if (in_place.has_root()) fail("a root after a refused receive");
        if (in_place.raw().data() != nullptr) {
            if (in_place.get_size() != kHeader) fail("a refused receive left another length than a failed reload");
            in_place.reset();
            auto fresh = Buffer::create(4096, cap);
            if (dense_save(in_place) != dense_save(fresh)) fail("reset() after a refused receive");
            if (mutate(in_place, rng) && mutate(fresh, rng) && dense_save(in_place) != dense_save(fresh))
                fail("refused bytes came back after reset()");
        }
    }

    // Admit: verdict and code only, on the storage as it is now.
    const auto c = receive<xo::XCheck::admit>(rx, in_place, wire, wire.size());
    const auto d = rx.reload<xo::XCheck::admit>(reloaded, wire);
    if (xo::detail::force_full_check && wire.size() > cap.value) {
        // Refused by its length, whatever the bytes (reload() may name one of
        // them). Otherwise both raise the maximum the sender outgrew.
        if (c || d || c.error().code != XErrc::capacity_exceeded) fail("prepare<admit>() past the maximum");
    } else if (bool(c) != bool(d) || (!c && c.error().code != d.error().code))
        fail(std::string("commit<admit>(): ") + (c ? "ok" : xo::to_string(c.error().code)) + ", reload<admit>(): " +
             (d ? "ok" : xo::to_string(d.error().code)));
    if (a && !c) fail("commit<admit>() refused what commit<full>() accepted");

    if (!receive<xo::XCheck::full>(rx, in_place, fixed_wire(), fixed_wire().size() + extra % 4096) ||
        dense_save(in_place) != fixed_wire())
        fail("the next receive");
}

void write_seed(const std::string& path, std::uint8_t first, std::uint8_t second, const std::string& wire) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    const std::uint8_t head[2] = {first, second};
    if (!f || std::fwrite(head, 1, 2, f) != 2 || std::fwrite(wire.data(), 1, wire.size(), f) != wire.size() ||
        std::fclose(f) != 0)
        fail("cannot write " + path);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    inject_crash_drill(data, size);
    if (size < 2) return 0;
    outcome_begin(data, size);
    check(data, size);
    outcome_end();
    return 0;
}

// Built wires (sparse ones too) over every kind of storage and action; one
// above the size commit() verifies inline.
extern "C" int XBufferFuzzWriteSeeds(const char* dir) {
    std::filesystem::create_directories(dir);
    std::mt19937_64 rng(20261222);
    int written = 0;
    for (int i = 0; i < 96; ++i, ++written) {
        const auto wire = i % 24 == 23 ? sized_wire(rng, 20000) : build_wire(rng);
        write_seed(std::string(dir) + "/seed-" + std::to_string(i) + ".bin", static_cast<std::uint8_t>(i % 32),
                   static_cast<std::uint8_t>((i * 7) % 256), wire);
    }
    std::cout << "fuzz_inplace_receive: wrote " << written << " seeds to " << dir << "\n";
    return 0;
}
