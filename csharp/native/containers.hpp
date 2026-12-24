#ifndef XBUFFER_CSHARP_CONTAINERS_HPP
#define XBUFFER_CSHARP_CONTAINERS_HPP

// The changes of vectors, sets and maps, driven by an XType table. They leave
// the image that the proxies of the C++ containers leave (xbuffer_proxy.hpp,
// xbuffer_containers.hpp): the same blocks in the same order, the same room
// asked for (csharp/tests/native compares them byte for byte).

#include "changes.hpp"
#include "walks.hpp"

#include <memory>
#include <string>

namespace xbuffer::csharp {

// The buffer behind one XCtl.
struct Core : detail::RuntimeBuffer {
    Core(XCtl& control, const XType& root, std::uint64_t schema_hash, std::uint64_t root_type_id, MaximumCapacity maximum)
        : RuntimeBuffer(
              detail::RuntimeType{
                  schema_hash, root_type_id, std::uint32_t(root.size), &root, &Walks::validate,
                  {[](XBufferCore& core, char* out, std::size_t limit, std::uint32_t slack_div) noexcept {
                       Core& self = of(core);
                       return Walks::write_wire(core, out, limit, slack_div, self.laying_out ? &self.moves : nullptr);
                   },
                   &Walks::measure},
                  Walks::reads_root_spare(root) ? &Walks::root_spare : nullptr, &Walks::measure_growth,
                  [](XBufferCore& core, detail::GrowthWriter& w) noexcept { Walks::write_growth(core, w, of(core).moves); },
                  [](XBufferCore& core) noexcept { of(core).moves.relaid(of(core).ctl); }},
              maximum),
          ctl(control) {}
    static Core& of(XBufferCore& core) noexcept { return static_cast<Core&>(core); }
    XBufferCore& base() noexcept { return *this; }

    XCtl& ctl;
    Moves moves;
    bool laying_out = false;  // inside xc_relayout: compact wires replace the image
    XDeltaCursor cursor;
    Changes changes;
    std::string wire;
};

// The head that a call changes, wherever a relayout has moved it: a path for
// the proxies' machinery (proxy_detail::Anchor).
struct Place {
    Core* core;
    Place(Core& c, std::uint32_t head) noexcept : core(&c) { c.moves.target = head; }
    template <bool Read = false>
    char* resolve(char* image) const noexcept { return image + core->moves.target; }
    Place copy() const noexcept { return *this; }
    Head& head() const noexcept { return *reinterpret_cast<Head*>(resolve(core->image())); }
};

// ---- room (fixed_detail, for run-time sizes) --------------------------------

struct Elements {
    const XType& type;
    std::size_t size, align;
    bool heads;   // elements hold containers: not trivially copyable in C++
    explicit Elements(const XType& e) noexcept
        : type(e), size(std::uint32_t(e.size)), align(std::uint32_t(e.align)), heads(e.headCount != 0) {}

    std::size_t max() const noexcept { return max_count(type); }
    std::uint32_t block(std::size_t count) const noexcept { return std::uint32_t(block_bytes(count * size)); }
    std::size_t next_capacity(std::size_t capacity) const noexcept {
        return capacity != 0 ? capacity * 2u : size >= 8u ? 4u : 32u / size;
    }
    std::size_t array_bytes(std::size_t count) const noexcept {
        return count > max() ? std::size_t(XBufferCore::MAX_PAYLOAD) + 1u : count * size + align + 24u;
    }
    std::size_t grow_bytes(std::size_t capacity) const noexcept { return array_bytes(next_capacity(capacity)); }
    std::size_t stage_bytes(std::size_t capacity) const noexcept {
        if (!heads) return 0;
        const std::size_t both = block_bytes(capacity * 2u * size) + block_bytes(size), grown = grow_bytes(capacity);
        return both > grown ? both - grown : 0u;
    }
    // deep_bytes(E{}): what the empty containers of a new element are counted for.
    std::size_t empty_bytes() const noexcept {
        std::size_t bytes = 0;
        for (std::int32_t i = 0; i < type.headCount; ++i)
            if (const XType& t = *type.headType[i]; t.kind != XK_String) bytes += std::uint32_t(t.elem->align) + 24u;
        return bytes;
    }
    // What one block of `fresh` bytes takes at the end instead of the head's own.
    std::size_t growth_bytes(const XBufferCore& core, const Head& head, std::size_t capacity) const noexcept {
        if (capacity <= head.capacity) return 0;
        if (capacity > max()) return std::size_t(XBufferCore::MAX_PAYLOAD) + 1u;
        if (head.capacity == 0) return fixed_detail::block_growth_bytes(core, nullptr, 0, block(capacity));
        return fixed_detail::block_growth_bytes(core, data_of(reinterpret_cast<const char*>(&head)), block(head.capacity),
                                                block(capacity));
    }
    // The capacity at the maximum, 0 when `need` has no room (refit_capacity).
    fixed_detail::Refit refit(XBufferCore& core, const Head& head, std::size_t need, std::size_t extra) const noexcept {
        if (need > max()) return {};
        fixed_detail::Refit fit = fixed_detail::refit_block(
            core, head.capacity != 0 ? data_of(reinterpret_cast<const char*>(&head)) : nullptr, block(head.capacity),
            block(need), extra, true);
        fit.capacity /= std::uint32_t(size);
        return fit;
    }
};

// ---- a container in place ----------------------------------------------------

// A vector, set or map whose room is made: XVectorCore's operations. They
// throw as those do and then leave the container as it was.
class Container {
public:
    Container(Core& core, const Elements& e, Head& head) noexcept : core_(core), e_(e), head_(head) {}

    char* data() const noexcept { return reinterpret_cast<char*>(&head_) + head_.delta; }

    void reserve(std::size_t capacity) {
        if (capacity <= head_.capacity) return;
        if (capacity > e_.max()) detail::throw_capacity_exceeded();
        const std::uint32_t bytes = e_.block(capacity);
        if (head_.capacity == 0) {
            publish(core_.allocate_block(bytes, 8));
        } else if (!core_.try_expand_block(data(), e_.block(head_.capacity), bytes, e_.heads ? nullptr : &head_.delta)) {
            void* const fresh = core_.allocate_block(bytes, 8);
            char* const old = data();
            move_run(static_cast<char*>(fresh));
            publish(fresh);
            core_.retire_block(old, e_.block(head_.capacity));
        }
        head_.capacity = std::uint32_t(capacity);
    }

    // One more element, every byte 0 but a key, before `index`: where it is.
    char* insert(std::uint32_t index, const std::string_view* key) {
        const std::uint32_t count = head_.size;
        if (!e_.heads) {
            if (count == head_.capacity) grow_one();
            char* const at = data() + index * e_.size;
            std::memmove(at + e_.size, at, (count - index) * e_.size);
            std::memset(at, 0, e_.size);
            head_.size = count + 1u;
            return at;
        }
        if (index == count) {
            if (count == head_.capacity) return append_grown(key);
            char* const at = data() + index * e_.size;
            build(at, key);
            head_.size = count + 1u;
            return at;
        }
        // Built in a block of its own first, as the element of a C++ insert.
        const std::uint32_t staged_block = std::uint32_t(block_bytes(e_.size));
        char* const staged = static_cast<char*>(core_.allocate_block(staged_block, 8));
        bool built = false;
        try {
            build(staged, key);
            built = true;
            if (count == head_.capacity) grow_one();
        } catch (...) {
            if (built) release(core_, e_.type, staged);
            core_.retire_block(staged, staged_block);
            throw;
        }
        char* const at = data() + index * e_.size;
        shift(at, at + e_.size, count - index);
        move_values(staged, at, 1);
        head_.size = count + 1u;
        core_.retire_block(staged, staged_block);
        return at;
    }

    void remove(std::uint32_t index) noexcept {
        const std::uint32_t last = head_.size - 1u;
        char* const at = data() + index * e_.size;
        if (e_.heads) {
            release(core_, e_.type, at);
            moved(at, e_.size, Moves::gone);
            if (index != last) shift(at + e_.size, at, last - index);
        } else {
            std::memmove(at, at + e_.size, (last - index) * e_.size);
        }
        head_.size = last;
        if (watched() && last == head_.capacity >> 2) note_spare();
    }

    void clear() noexcept {
        const std::uint32_t count = head_.size;
        if (count == 0) return;
        if (e_.heads) {
            char* const first = data();
            for (std::uint32_t i = 0; i < count; ++i) release(core_, e_.type, first + i * e_.size);
            moved(first, count * e_.size, Moves::gone);
        }
        head_.size = 0;
        if (watched() && count > head_.capacity >> 2) note_spare();
    }

    // Plain elements only; `source` lies outside the image unless they fit.
    void assign(const void* source, std::uint32_t count) {
        if (count == 0) return clear();
        if (count > head_.capacity) {
            if (head_.capacity == 0) {
                publish(core_.allocate_block(e_.block(count), 8));
                head_.capacity = count;
            } else {
                const auto fresh_block = [&](std::size_t capacity) {
                    void* const fresh = core_.allocate_block(e_.block(capacity), 8);
                    char* const old = data();
                    publish(fresh);
                    core_.retire_block(old, e_.block(head_.capacity));
                    head_.capacity = std::uint32_t(capacity);
                };
                grow_or_refit((std::max)(std::size_t(count), (std::min)(e_.max(), std::size_t(head_.capacity) * 2u)), count,
                              fresh_block, [&](std::size_t capacity) { reserve(capacity); });
            }
            std::memcpy(data(), source, count * e_.size);
            head_.size = count;
            return;
        }
        std::memmove(data(), source, count * e_.size);
        const std::uint32_t old = head_.size, quarter = head_.capacity >> 2;
        head_.size = count;
        if (watched() && count <= quarter && old > quarter) note_spare();
    }

    // Ends every container in the value of `type` at `at`: their blocks are
    // freed and their heads empty, in a destructor's order: the members from
    // the last to the first, a container's elements from the first on.
    static void release(Core& core, const XType& type, char* at) noexcept {
        for (std::int32_t k = type.headCount; k-- > 0;) {
            const XType& t = *type.headType[k];
            Head& head = *reinterpret_cast<Head*>(at + type.headAt[k]);
            if (t.kind == XK_String) {
                XString& text = text_at(at + type.headAt[k]);
                if (!text.is_inline() && head.delta != 0) {
                    char* const block = reinterpret_cast<char*>(&head) + head.delta;
                    const std::size_t bytes = std::size_t(head.capacity) + 1u;
                    head = {};
                    core.retire_block(block, std::uint32_t(block_bytes(bytes)));
                }
                head = {};
                continue;
            }
            const Head old = head;
            head = {};
            if (old.delta == 0) continue;
            const Elements e(*t.elem);
            char* const first = reinterpret_cast<char*>(&head) + old.delta;
            if (e.heads) {
                for (std::uint32_t n = 0; n < old.size; ++n) release(core, e.type, first + n * e.size);
                core.moves.moved(core.ctl, std::uint32_t(first - core.image()), std::uint32_t(old.size * e.size), Moves::gone);
            }
            core.retire_block(first, e.block(old.capacity));
        }
    }

private:
    void publish(void* block) noexcept {
        head_.delta = std::int32_t(static_cast<char*>(block) - reinterpret_cast<char*>(&head_));
    }
    // The heads of `count` elements that lie `by` bytes from where their deltas count.
    void rebase(char* first, std::uint32_t count, std::int32_t by) const noexcept {
        for (std::uint32_t i = 0; i < count; ++i)
            for (std::int32_t k = 0; k < e_.type.headCount; ++k) {
                Head& head = *reinterpret_cast<Head*>(first + i * e_.size + std::uint32_t(e_.type.headAt[k]));
                if (e_.type.headType[k]->kind == XK_String && (head.capacity & XString::inline_flag) != 0) continue;
                if (head.delta != 0) head.delta -= by;
            }
    }
    void empty_heads(char* at) const noexcept {
        for (std::int32_t k = 0; k < e_.type.headCount; ++k) *reinterpret_cast<Head*>(at + e_.type.headAt[k]) = {};
    }
    void move_values(char* from, char* to, std::uint32_t count) const noexcept {
        std::memcpy(to, from, count * e_.size);
        rebase(to, count, std::int32_t(to - from));
        for (std::uint32_t i = 0; i < count; ++i) empty_heads(from + i * e_.size);
    }
    // The live elements into a fresh block.
    void move_run(char* fresh) noexcept {
        char* const old = data();
        if (!e_.heads) {
            std::memcpy(fresh, old, head_.size * e_.size);
            return;
        }
        move_values(old, fresh, head_.size);
        moved(old, head_.size * e_.size, std::int32_t(fresh - old));
    }
    // `count` elements with heads one place up or down.
    void shift(char* from, char* to, std::uint32_t count) noexcept {
        std::memmove(to, from, count * e_.size);
        rebase(to, count, std::int32_t(to - from));
        empty_heads(to < from ? to + count * e_.size : from);
        moved(from, count * e_.size, std::int32_t(to - from));
    }
    void moved(const char* from, std::size_t bytes, std::int32_t shift) noexcept {
        core_.moves.moved(core_.ctl, std::uint32_t(from - core_.image()), std::uint32_t(bytes), shift);
    }

    void build(char* at, const std::string_view* key) const {
        std::memset(at, 0, e_.size);
        if (key) text_at(at).assign(*key);
    }
    // grow(capacity), or at the maximum refit(a smaller one that takes `need`).
    template <class Grow, class Refit>
    void grow_or_refit(std::size_t capacity, std::size_t need, Grow&& grow, Refit&& refit) {
        std::uint32_t less = 0;
        try {
            return grow(capacity);
        } catch (const XBadAlloc& refused) {
            if (refused.code() != XErrc::capacity_exceeded) throw;
            less = e_.refit(core_, head_, need, 0).capacity;
            if (less == 0) throw;
        }
        refit(less);
    }
    std::size_t grown_capacity() const {
        if (head_.size == e_.max()) detail::throw_capacity_exceeded();
        return (std::max)(std::size_t(head_.size) + 1u, (std::min)(e_.max(), e_.next_capacity(head_.capacity)));
    }
    void grow_one() {
        const auto grow = [&](std::size_t capacity) { reserve(capacity); };
        grow_or_refit(grown_capacity(), std::size_t(head_.size) + 1u, grow, grow);
    }
    // An element with heads after the last one of a full block: built in the
    // new block before the others move there.
    char* append_grown(const std::string_view* key) {
        std::uint32_t capacity = 0;
        char* fresh = nullptr;
        const auto grow = [&](std::size_t wanted) {
            const std::uint32_t bytes = e_.block(wanted);
            if (head_.capacity == 0 || !core_.try_expand_block(data(), e_.block(head_.capacity), bytes))
                fresh = static_cast<char*>(core_.allocate_block(bytes, 8));
            capacity = std::uint32_t(wanted);
        };
        grow_or_refit(grown_capacity(), std::size_t(head_.size) + 1u, grow, grow);
        char* const at = (fresh ? fresh : data()) + head_.size * e_.size;
        if (!fresh) {
            head_.capacity = capacity;
            build(at, key);
        } else {
            try {
                build(at, key);
            } catch (...) {
                core_.retire_block(fresh, e_.block(capacity));
                throw;
            }
            char* const old = data();
            const std::uint32_t old_capacity = head_.capacity;
            if (head_.size != 0) move_run(fresh);
            publish(fresh);
            head_.capacity = capacity;
            if (old_capacity != 0) core_.retire_block(old, e_.block(old_capacity));
        }
        ++head_.size;
        return at;
    }

    // The spare capacity that a send counts (XBufferCore::note_spare_head).
    bool watched() const noexcept {
        return head_.capacity >= (XBufferCore::spare_watch_min_bytes + e_.size - 1u) / e_.size;
    }
    void note_spare() const noexcept { XBufferCore::note_spare_head(&head_, std::uint32_t(e_.size)); }

    Core& core_;
    const Elements& e_;
    Head& head_;
};

// ---- changes that may need room (proxy_detail) -------------------------------

// Anchor::room_at_maximum for the container at `place`.
inline XErrc room_at_maximum(const Place& place, const Elements& e, std::size_t need, std::size_t extra) noexcept {
    Core& core = *place.core;
    if (need > XBufferCore::MAX_PAYLOAD || extra > XBufferCore::MAX_PAYLOAD) return XErrc::capacity_exceeded;
    const std::size_t head = std::size_t(place.resolve(core.image()) - core.image());
    const detail::GrowthRequest request{head, need > e.max() ? 0u : e.block(need), extra};
    if (request.block != 0 && core.layout_pays() && core.relayout_for_growth(request) == XErrc::ok) return XErrc::ok;
    if (need > place.head().capacity) {
        const fixed_detail::Refit fit = e.refit(core, place.head(), need, extra);
        if (fit.capacity != 0) {
            const XErrc room = core.make_proxy_room(XBufferCore::size_type(fit.bytes + extra));
            if (room != XErrc::ok) return room;
            try {
                Container(core, e, place.head()).reserve(fit.capacity);
            } catch (const std::bad_alloc&) {
                return XErrc::out_of_storage;
            }
            return XErrc::ok;
        }
    } else if (extra == 0 || core.make_proxy_room(XBufferCore::size_type(extra)) == XErrc::ok) {
        return XErrc::ok;
    }
    return request.block == 0 ? XErrc::capacity_exceeded : core.relayout_for_growth(request);
}

// Makes room for `bytes`, then runs change(container): ok, or the failure.
// At the maximum, room for `need` elements and `extra` bytes will do.
template <class Change>
XErrc change_with_room(const Place& place, const Elements& e, std::size_t bytes, std::size_t need, std::size_t extra,
                       Change&& change) noexcept {
    Core& core = *place.core;
    proxy_detail::Anchor anchor(core.control());
    if (core.error() != XErrc::ok) return core.error();
    (void)anchor.run_allocating(bytes, [&](char*) { change(Container(core, e, place.head())); },
                                [&] { return room_at_maximum(place, e, need, extra); });
    return core.error();
}

inline XErrc open(Core& core, const XType& type, std::uint32_t head, std::uint32_t index, const std::string_view* key,
                  std::uint32_t& at) noexcept {
    const Elements e(*type.elem);
    const Place place(core, head);
    const Head& now = place.head();
    const bool keyed = type.kind != XK_Vector, end = index == now.size, full = now.size == now.capacity;
    char* made = nullptr;
    XErrc code = XErrc::ok;
    if (!full && (keyed ? !e.heads : end)) {
        made = Container(core, e, place.head()).insert(index, nullptr);
    } else {
        std::size_t bytes, extra;
        if (!keyed && end) {
            bytes = e.growth_bytes(core, now, e.next_capacity(now.capacity));
            extra = 0;
        } else {
            extra = keyed ? (key ? key->size() + 24u : 0u) : e.empty_bytes();
            const std::size_t stage = !end && full ? e.stage_bytes(now.capacity) : 0u;
            bytes = e.grow_bytes(now.capacity) + extra + stage;
            if (!keyed) extra += stage;
        }
        if (e.heads) extra += e.array_bytes(1);
        code = change_with_room(place, e, bytes, std::size_t(now.size) + 1u, extra,
                                [&](Container c) { made = c.insert(index, key); });
    }
    if (code == XErrc::ok) at = std::uint32_t(made - core.image());
    return code;
}

inline XErrc reserve(Core& core, const XType& type, std::uint32_t head, std::uint32_t capacity) noexcept {
    const Elements e(*type.elem);
    const Place place(core, head);
    const Head& now = place.head();
    if (capacity <= now.capacity) return XErrc::ok;
    if (capacity > e.max()) return XErrc::capacity_exceeded;
    std::size_t wanted = capacity, bytes = 0;
    if (type.kind == XK_Vector) {
        bytes = e.growth_bytes(core, now, wanted);
    } else {
        wanted = (std::max)(wanted, (std::min)(e.max(), std::size_t(now.capacity) * 2u));
        bytes = e.array_bytes(wanted);
    }
    return change_with_room(place, e, bytes, capacity, 0, [&](Container c) {
        if (place.head().capacity < capacity) c.reserve(wanted);
    });
}

inline XErrc assign(Core& core, const XType& type, std::uint32_t head, const void* source, std::uint32_t count) noexcept {
    const Elements e(*type.elem);
    const Place place(core, head);
    const Head& now = place.head();
    if (count <= now.capacity) {
        Container(core, e, place.head()).assign(source, count);
        return XErrc::ok;
    }
    if (count > e.max()) return XErrc::capacity_exceeded;
    std::unique_ptr<char[]> copy;   // the image may move, and the source with it
    const std::size_t bytes = count * e.size;
    if (const auto at = reinterpret_cast<std::uintptr_t>(source) - reinterpret_cast<std::uintptr_t>(core.image());
        at < core.raw_size()) {
        copy.reset(new (std::nothrow) char[bytes]);
        if (!copy) return XErrc::host_allocation_failed;
        std::memcpy(copy.get(), source, bytes);
        source = copy.get();
    }
    const std::size_t capacity = (std::max)(std::size_t(count), (std::min)(e.max(), std::size_t(now.capacity) * 2u));
    return change_with_room(place, e, e.block(capacity), count, 0, [&](Container c) { c.assign(source, count); });
}

} // namespace xbuffer::csharp

#endif
