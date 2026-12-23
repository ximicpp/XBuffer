#ifndef XBUFFER_CSHARP_MOVES_HPP
#define XBUFFER_CSHARP_MOVES_HPP

// Where the elements that C# views name have moved to, so that a view made
// before an insertion, a growth or a relayout still finds its element.

#include "xbuffer_core.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <vector>

namespace xbuffer::csharp {

// One step for each version of XCtl since `first_`: a range that moved or
// ended, or the many ranges that one relayout moved.
class Moves {
public:
    struct Range {
        std::uint32_t from, to;  // [from, to) before the step
        std::int32_t shift;      // to where it is after it
    };
    static constexpr std::int32_t gone = 1;  // not a shift: every one is a multiple of 4

    // The offset of the head that the running call changes: kept up to date.
    std::uint32_t target = 0;

    // Bytes that lie side by side.
    struct Run {
        std::uint32_t offset, bytes;
    };

    // Where a run that lay there at `version` lies now: at least its first
    // byte, and as much after it as every step moved together with it. The
    // offset is XC_REMOVED or XC_FAILED when the first byte is gone or unknown.
    Run follow(Run run, std::uint32_t version, std::uint32_t root_end) noexcept {
        const std::uint32_t passed = version - first_;   // modulo 2^32, as the versions are
        const std::size_t count = steps_.size();
        // The root object never moves: its views end with the content, not with the steps kept here.
        if (run.offset < root_end) {
            if (std::uint32_t(count) - passed > since_replaced_) run.offset = XC_FAILED;
        } else if (passed > count) {
            run.offset = XC_FAILED;
        } else if (count - passed < 2 * smallest) {
            return walk(run, passed, count);
        } else {
            return leap(run, passed);
        }
        return run;
    }

    // The content is another one: no older view finds anything.
    void replaced(XCtl& c) noexcept {
        steps_.clear();
        ranges_.clear();
        for (auto& level : merged_) level.clear();
        dropped_ = 0;
        since_replaced_ = 0;
        first_ = ++c.version;
    }
    void moved(XCtl& c, std::uint32_t from, std::uint32_t bytes, std::int32_t shift) noexcept {
        if (bytes == 0) return;
        const Range step{from, from + bytes, shift};
        if (target - from < bytes) target = shift == gone ? XC_REMOVED : target + std::uint32_t(shift);
        add(c, step);
    }

    // The ranges of one relayout, collected while it is written: taken over
    // (relaid) when it replaces the content, else the next begin() drops them.
    void begin() noexcept {
        next_.clear();
        next_target_ = target;
        lost_ = false;
    }
    void collect(std::uint32_t from, std::size_t bytes, std::uint32_t to) noexcept {
        if (target - from < bytes) next_target_ = target - from + to;
        try {
            next_.push_back({from, from + std::uint32_t(bytes), std::int32_t(to - from)});
        } catch (const std::bad_alloc&) {
            lost_ = true;
        }
    }
    void relaid(XCtl& c) noexcept {
        target = next_target_;
        if (lost_) return replaced(c);
        if (next_.empty()) return;
        std::sort(next_.begin(), next_.end(), [](const Range& a, const Range& b) { return a.from < b.from; });
        trim(next_.size() + 1);
        const Range step{dropped_ + std::uint32_t(ranges_.size()), std::uint32_t(next_.size()), many};
        try {
            ranges_.insert(ranges_.end(), next_.begin(), next_.end());
        } catch (const std::bad_alloc&) {
            return replaced(c);
        }
        add(c, step);
    }

private:
    static constexpr std::int32_t many = 2;     // `to` of ranges_, from `from` on
    static constexpr std::size_t most = 65536;  // steps and ranges; past it the older half goes

    Run pass(Run run, const Range& step) const noexcept {
        const Range* range = &step;
        if (step.shift == many) {
            const Range* const begin = ranges_.data() + std::uint32_t(step.from - dropped_);
            const Range* const end = begin + step.to;
            range = std::upper_bound(begin, end, run.offset, [](std::uint32_t at, const Range& r) { return at < r.to; });
            if (range == end) return run;
        }
        if (run.offset < range->from) {
            run.bytes = (std::min)(run.bytes, range->from - run.offset);
        } else if (run.offset < range->to) {
            run.bytes = (std::min)(run.bytes, range->to - run.offset);
            run.offset = range->shift == gone ? XC_REMOVED : run.offset + std::uint32_t(range->shift);
        }
        return run;
    }
    Run walk(Run run, std::size_t i, std::size_t end) const noexcept {
        const Range* const last = steps_.data() + end;
        for (const Range* step = steps_.data() + i; step != last && run.offset != XC_REMOVED; ++step) run = pass(run, *step);
        return run;
    }

    // ---- many steps at once ----
    // What 64, 512 or 4,096 steps in a row did together, as one sorted list,
    // which a view that is older than all of them passes with one search. To
    // make it costs as much as a few dozen walks over its steps, so it waits
    // until some views have walked there.

    // The bytes from `from` on, up to the next piece, go by `shift`, or are gone.
    struct Piece {
        std::uint32_t from;
        std::int32_t shift;
    };
    using Pieces = std::vector<Piece>;
    struct Merged {
        Pieces pieces;              // empty: not made yet
        std::uint32_t walks = 0;    // over its steps since the last try
    };
    static constexpr std::size_t smallest = 64, factor = 8, levels = 3;
    static constexpr std::uint32_t walks_first = 16;
    static constexpr std::size_t size_of(std::size_t level) noexcept {
        return level == 0 ? smallest : factor * size_of(level - 1);
    }
    // Lists start where the version is a multiple of their size, so that they
    // stay right when older steps go: so many steps after `version`.
    static std::size_t to_next(std::size_t size, std::uint32_t version) noexcept { return (0u - version) & (size - 1u); }

    // The piece with `offset`, of `count` from `at` on.
    static const Piece* find(const Piece* at, std::size_t count, std::uint32_t offset) noexcept {
        for (; count > 1; count -= count / 2) at += at[count / 2].from <= offset ? count / 2 : 0;
        return at;
    }
    static std::uint64_t length(const Piece* piece, const Piece* end) noexcept {
        return (piece + 1 == end ? std::uint64_t(1) << 32 : piece[1].from) - piece->from;
    }

    Run leap(Run run, std::size_t i) noexcept {
        const std::size_t end = steps_.size();
        while (i != end && run.offset != XC_REMOVED) {
            const std::uint32_t version = first_ + std::uint32_t(i);
            const Pieces* pieces = nullptr;
            std::size_t size = 0;
            for (std::size_t level = levels; level-- != 0 && !pieces;) {
                size = size_of(level);
                if (version % size == 0 && end - i >= size) pieces = merged(level, i);
            }
            if (pieces) {
                const Piece* const piece = find(pieces->data(), pieces->size(), run.offset);
                const std::uint64_t left = length(piece, pieces->data() + pieces->size()) - (run.offset - piece->from);
                run.bytes = std::uint32_t((std::min)(std::uint64_t(run.bytes), left));
                run.offset = piece->shift == gone ? XC_REMOVED : run.offset + std::uint32_t(piece->shift);
            } else {
                size = (std::min)(end - i, smallest - version % smallest);
                run = walk(run, i, i + size);
            }
            i += size;
        }
        return run;
    }

    // The list of the steps from `i` on; null: walk them.
    const Pieces* merged(std::size_t level, std::size_t i) noexcept {
        const std::size_t size = size_of(level), at = (i - to_next(size, first_)) / size;
        try {
            auto& lists = merged_[level];
            if (lists.size() <= at) lists.resize(at + 1u);
            Merged& list = lists[at];
            if (list.pieces.empty()) {
                if (++list.walks <= walks_first) return nullptr;
                list.walks = 0;
                Pieces all, work;
                merge(i, size, all, work);
                list.pieces.assign(all.begin(), all.end());
            }
            return &list.pieces;
        } catch (const std::bad_alloc&) {
            return nullptr;
        }
    }
    // Appends to `all` the list of `count` steps, a power of 2, from `i` on.
    void merge(std::size_t i, std::size_t count, Pieces& all, Pieces& work) const {
        for (std::size_t level = 0; level != levels; ++level) {
            if (size_of(level) != count) continue;
            const auto& lists = merged_[level];
            const std::size_t at = (i - to_next(count, first_)) / count;
            if (at >= lists.size() || lists[at].pieces.empty()) break;
            all.insert(all.end(), lists[at].pieces.begin(), lists[at].pieces.end());
            return;
        }
        const std::size_t first = all.size();
        work.clear();
        if (count == 1) {
            list(steps_[i], work);
        } else {
            merge(i, count / 2, all, work);
            const std::size_t second = all.size();
            merge(i + count / 2, count / 2, all, work);
            work.clear();
            join(all.data() + first, all.data() + second, all.data() + all.size(), work);
            all.resize(first);
        }
        all.insert(all.end(), work.begin(), work.end());
    }
    static void put(Pieces& to, std::uint32_t from, std::int32_t shift) {
        if (!to.empty() && to.back().from == from) to.pop_back();
        if (to.empty() || to.back().shift != shift) to.push_back({from, shift});
    }
    // What a step writes over is gone. So the pieces never lie on each other
    // after their steps, and a range adds four of them to a list at most.
    void list(const Range& step, Pieces& to) const {
        if (step.shift == many) {   // a relayout moves everything that views may name
            const Range* const ranges = ranges_.data() + std::uint32_t(step.from - dropped_);
            put(to, 0, gone);
            for (std::uint32_t i = 0; i != step.to; ++i) {
                put(to, ranges[i].from, ranges[i].shift);
                put(to, ranges[i].to, gone);
            }
            return;
        }
        const std::uint32_t shift = std::uint32_t(step.shift);
        put(to, 0, 0);
        if (step.shift < 0) {
            put(to, step.from + shift, gone);
            put(to, (std::min)(step.to + shift, step.from), 0);
        }
        put(to, step.from, step.shift);
        put(to, step.to, 0);
        if (step.shift > gone) {
            put(to, (std::max)(step.from + shift, step.to), gone);
            put(to, step.to + shift, 0);
        }
    }
    // The pieces [first, second), and after them [second, end).
    static void join(const Piece* first, const Piece* second, const Piece* end, Pieces& to) {
        const Piece* then = second;
        for (const Piece* piece = first; piece != second; ++piece) {
            if (piece->shift == gone) {
                put(to, piece->from, gone);
                continue;
            }
            const std::uint32_t shift = std::uint32_t(piece->shift), from = piece->from + shift;
            const std::uint64_t until = from + length(piece, second);
            if (from - then->from >= length(then, end)) then = find(second, std::size_t(end - second), from);
            for (;; ++then) {
                put(to, (std::max)(from, then->from) - shift,
                    then->shift == gone ? gone : std::int32_t(shift + std::uint32_t(then->shift)));
                if (then + 1 == end || then[1].from >= until) break;
            }
        }
    }

    // (Without host memory for the step, older views end.)
    void add(XCtl& c, const Range& step) noexcept {
        trim(1);
        try {
            steps_.push_back(step);
        } catch (const std::bad_alloc&) {
            return replaced(c);
        }
        ++c.version;
        ++since_replaced_;
    }
    // Only views of elements end, those older than the steps that stay.
    void trim(std::size_t more) noexcept {
        if (steps_.size() + ranges_.size() + more <= most) return;
        std::size_t drop = steps_.size(), kept = 0, ranges = ranges_.size();
        while (drop != 0) {
            const std::size_t of_step = steps_[drop - 1].shift == many ? steps_[drop - 1].to : 0u;
            if (kept + 1u + of_step > most / 2) break;
            kept += 1u + of_step;
            ranges -= of_step;
            --drop;
        }
        for (std::size_t level = 0; level != levels; ++level) {
            auto& lists = merged_[level];
            const std::size_t size = size_of(level);
            const std::size_t old = (drop + to_next(size, first_ + std::uint32_t(drop)) - to_next(size, first_)) / size;
            lists.erase(lists.begin(), lists.begin() + std::ptrdiff_t((std::min)(old, lists.size())));
        }
        steps_.erase(steps_.begin(), steps_.begin() + std::ptrdiff_t(drop));
        ranges_.erase(ranges_.begin(), ranges_.begin() + std::ptrdiff_t(ranges));
        first_ += std::uint32_t(drop);
        dropped_ += std::uint32_t(ranges);
    }

    std::vector<Range> steps_, ranges_, next_;
    std::array<std::vector<Merged>, levels> merged_;    // of the steps that stay
    std::uint64_t since_replaced_ = 0;  // steps, dropped ones too; 64 bits: a content may see more than 2^32
    std::uint32_t dropped_ = 0;      // of ranges_, since the last replaced()
    std::uint32_t first_ = 0;        // the version before steps_[0]
    std::uint32_t next_target_ = 0;  // `target` in the relayout being written
    bool lost_ = false;
};

} // namespace xbuffer::csharp

#endif
