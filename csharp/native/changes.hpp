#ifndef XBUFFER_CSHARP_CHANGES_HPP
#define XBUFFER_CSHARP_CHANGES_HPP

// Which elements the deltas changed (xc_changed): what XDeltaChanges does for a
// C++ type, driven by an XType table. The marks are the same
// (csharp/tests/native compares the answers); here they add up over deltas.

#include "walks.hpp"
#include "../../experimental/xbuffer_delta_changes.hpp"

namespace xbuffer::csharp {

// detail::DeltaMarkWalk, which says what each step is for.
struct MarkWalk {
    detail::DeltaMarks& marks;
    const char* image;
    const char* before;
    std::size_t root_end;
    bool deep = true;

    void root(const XType& type) noexcept {
        const char* const at = image + XWIRE_PAYLOAD_BEGIN;
        deep = marked_below(type, at);
        (void)walk(type, at);
    }

private:
    std::size_t offset(const char* p) const noexcept { return std::size_t(p - image); }
    static bool is_text(const XType& t) noexcept { return t.kind == XK_String; }
    static std::size_t size_of(const XType& t) noexcept { return std::uint32_t(t.size); }

    bool walk(const XType& type, const char* at) const noexcept {
        if (type.headCount == 0) return false;
        if (is_text(type)) return text_marked(at) && told(at);
        if (type.kind != XK_Record) return walk_elements(*type.elem, at) && told(at);
        if (type.order == XS_Optional && marks.any(offset(at), 1)) return mark(type, at);
        bool any = false;
        for (std::int32_t i = 0; i < type.fieldCount; ++i) any |= walk(*type.fieldType[i], at + type.fieldAt[i]);
        return any;
    }
    bool within(const XType& type, const char* at) const noexcept {
        bool any = false;
        for (std::int32_t i = 0; i < type.headCount; ++i) {
            const XType& t = *type.headType[i];
            const char* const head = at + type.headAt[i];
            const std::uint32_t n = load<Head>(head).size;
            if (is_text(t) ? text_marked(head) : n != 0 && walk_kept(*t.elem, data_of(head), n)) any = told(head);
        }
        return any;
    }
    bool text_marked(const char* head) const noexcept {
        const std::uint32_t n = load<Head>(head).size;
        return !text_at(head).is_inline() && n != 0 && marks.any(offset(data_of(head)), n);
    }
    // Not 0 where within() is true, and nearly always 0 where it is false: the
    // marks of the whole 64-byte blocks that the blocks of a value lie in. The
    // table is read once for all elements of a container.
    class Glance {
    public:
        Glance(const MarkWalk& walk, const XType& type) noexcept
            : marks_(walk.marks), masks_(walk.marks.masks()), image_(walk.image), count_(type.headCount) {
            for (std::int32_t i = 0; i < (std::min)(count_, most); ++i) {
                const XType& t = *type.headType[i];
                heads_[i] = {type.headAt[i], is_text(t) ? 1u : std::uint32_t(t.elem->size), is_text(t),
                             !is_text(t) && t.elem->headCount != 0 ? t.elem : nullptr};
            }
        }
        XBUFFER_DETAIL_INLINE std::uint64_t operator()(const MarkWalk& walk, const char* at) const noexcept {
            if (count_ > most) return 1;
            std::uint64_t all = 0;
            for (std::int32_t i = 0; i < count_; ++i) {
                const Of& h = heads_[i];
                const char* const head = at + h.at;
                if (h.text && text_at(head).is_inline()) continue;
                const std::uint32_t n = load<std::uint32_t>(head + offsetof(Head, size));
                const char* const data = data_of(head);
                all |= block(data, std::size_t(n) * h.size);
                if (h.inner) all |= Glance(walk, *h.inner).each(walk, data, n, h.size);
            }
            return all;
        }

    private:
        static constexpr std::int32_t most = 6;
        struct Of {
            std::int32_t at;
            std::uint32_t size;    // of an element
            bool text;
            const XType* inner;    // the element's type, when it has heads itself
        };
        XBUFFER_DETAIL_NOINLINE std::uint64_t each(const MarkWalk& walk, const char* element, std::uint32_t n,
                                                   std::size_t size) const noexcept {
            std::uint64_t all = 0;
            for (; n != 0; --n, element += size) all |= (*this)(walk, element);
            return all;
        }
        XBUFFER_DETAIL_INLINE std::uint64_t block(const char* p, std::size_t bytes) const noexcept {
            // (No bytes: a look at a neighbor, or last < first.)
            const std::size_t at = std::size_t(p - image_), last = (at + bytes - 1u) / 64u;
            std::size_t b = at / 64u;
            if (last - b > 32u) [[unlikely]] return bytes != 0 && marks_.any(at, bytes);
            std::uint64_t all = masks_[b];
            while (b != last) all |= masks_[++b];
            return all;
        }

        const detail::DeltaMarks& marks_;
        const std::uint64_t* masks_;
        const char* image_;
        std::int32_t count_;
        Of heads_[most];
    };
    bool told(const char* head) const noexcept {
        marks.mark(offset(head), 1);
        return true;
    }

    bool walk_elements(const XType& e, const char* head) const noexcept {
        const std::uint32_t n = load<Head>(head).size;
        if (n == 0) return false;
        const std::size_t at = offset(head), size_at = at + offsetof(Head, size);
        const std::uint32_t kept = marks.any(at, sizeof(Head::delta))        ? 0u
                                   : marks.any(size_at, sizeof(Head::size)) ? size_before(size_at, n)
                                                                             : n;
        const char* const first = data_of(head);
        if (kept < n) mark_elements(e, first + kept * size_of(e), n - kept);
        return (kept != 0 && walk_kept(e, first, kept)) || kept < n;
    }
    bool walk_kept(const XType& e, const char* elements, std::uint32_t n) const noexcept {
        const std::size_t size = size_of(e), first = offset(elements), end = first + n * size;
        std::size_t at = marks.next(first, end);
        if (e.headCount == 0) return at < end;
        bool any = false;
        if (!deep) {
            while (at < end) {
                const std::size_t element = (at - first) / size * size;
                (void)walk(e, elements + element);
                any = true;
                at = marks.next(first + element + size, end);
            }
            return any;
        }
        const Glance glance(*this, e);
        std::size_t past = first;
        for (; n != 0; --n, elements += size) {
            past += size;
            if (at < past) {
                (void)walk(e, elements);
                any = true;
                at = marks.next(past, end);
            } else if (glance(*this, elements) != 0) {
                any |= within(e, elements);
            }
        }
        return any;
    }
    std::uint32_t size_before(std::size_t at, std::uint32_t n) const noexcept {
        if (at + sizeof(n) <= root_end) return (std::min)(load<std::uint32_t>(before + at), n);
        for (std::size_t k = 0; k < sizeof(n); ++k)
            if (marks.any(at + k, 1)) n &= ~(std::uint32_t(0xFF) << (8 * k));
        return n;
    }

    bool mark(const XType& type, const char* at) const noexcept {
        marks.mark(offset(at), size_of(type));
        mark_owned(type, at);
        return true;
    }
    void mark_elements(const XType& e, const char* at, std::uint32_t count) const noexcept {
        marks.mark(offset(at), count * size_of(e));
        if (e.headCount == 0) return;
        for (; count != 0; --count, at += size_of(e)) mark_owned(e, at);
    }
    void mark_owned(const XType& type, const char* at) const noexcept {
        for (std::int32_t i = 0; i < type.headCount; ++i) {
            const char* const head = at + type.headAt[i];
            if (!is_text(*type.headType[i])) mark_elements(*type.headType[i]->elem, data_of(head), load<Head>(head).size);
        }
    }

    bool marked_below(const XType& type, const char* object) const noexcept {
        std::size_t at = root_end;
        for (int looks = 0; looks < 16; ++looks) {
            at = marks.next(at, marks.used());
            if (at >= marks.used()) return false;
            at = block_end(type, object, at);
            if (at == 0) return true;
        }
        return true;
    }
    std::size_t block_end(const XType& type, const char* object, std::size_t at) const noexcept {
        for (std::int32_t i = 0; i < type.headCount; ++i) {
            const XType& t = *type.headType[i];
            const char* const head = object + type.headAt[i];
            const Head h = load<Head>(head);
            if (h.capacity == 0 || (is_text(t) && text_at(head).is_inline())) continue;
            const std::size_t bytes = is_text(t) ? std::size_t(h.capacity) + 1u : h.capacity * size_of(*t.elem);
            const std::size_t first = offset(data_of(head)), end = first + block_bytes(bytes);
            if (at >= first && at < end) return end;
        }
        return 0;
    }
};

// What changed since clear(), over all deltas applied since.
class Changes {
public:
    // From now on. Until the first time nothing is kept, and everything counts as changed.
    void clear(const XCtl& c, const XType& type, std::size_t used, const XDeltaCursor& cursor) noexcept {
        on_ = true;
        older_.reset();
        read_ = false;
        all_ = !last_.start(reinterpret_cast<const char*>(c.image), used, end_of(type), cursor);
        version_ = c.version;
    }

    // Before a delta is applied, and after it was.
    void before(const XCtl& c) noexcept {
        if (on_ && !all_) all_ = c.version != version_ || (read_ && !older_.add(last_.marks()));
    }
    void applied(const XCtl& c, const XType& type, std::size_t used, std::span<const std::byte> delta,
                 const XDeltaCursor& cursor) noexcept {
        if (!on_) return;
        bool known = false;
        (void)last_.take(reinterpret_cast<const char*>(c.image), used, end_of(type), delta, cursor, known);
        if (known) {
            const detail::DeltaMarkWalk walk = last_.walk();
            MarkWalk{walk.marks, walk.image, walk.before, walk.root_end}.root(type);
            last_.kept();
        }
        read_ = true;
        all_ |= last_.everything();
        version_ = c.version;
    }

    // The first of the elements from `from` on that changed, or count, and in
    // `end` the next one after it that did not.
    std::uint32_t next(const XCtl& c, std::size_t first, std::size_t stride, std::uint32_t count, std::uint32_t from,
                       std::uint32_t& end) const noexcept {
        end = count;
        if (from >= count) return count;
        const std::size_t past = first + count * stride;
        if (!on_ || all_ || c.version != version_ || !last_.marks().holds(first, count * stride)) return from;
        const std::size_t at = marked(first + from * stride, past);
        if (at == past) return count;
        const std::uint32_t found = end = std::uint32_t((at - first) / stride);
        for (std::size_t e = first + found * stride; end < count && marked(e, e + stride) != e + stride; e += stride) ++end;
        return found;
    }

private:
    static std::size_t end_of(const XType& type) noexcept { return XWIRE_PAYLOAD_BEGIN + std::uint32_t(type.size); }
    std::size_t marked(std::size_t at, std::size_t end) const noexcept {
        const std::size_t now = last_.marks().next(at, end), known = (std::min)(end, older_.used());
        const std::size_t then = older_.next(at, known);
        return then < known ? (std::min)(now, then) : now;
    }

    detail::DeltaChanges last_;  // the last delta's
    detail::DeltaMarks older_;   // those of the deltas before it, since clear()
    std::uint32_t version_ = 0;  // XCtl.version that the marks are of
    bool on_ = false, read_ = false, all_ = true;  // read_: last_ has the marks of a delta
};

} // namespace xbuffer::csharp

#endif
