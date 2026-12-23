#ifndef XBUFFER_CSHARP_MOVES_HPP
#define XBUFFER_CSHARP_MOVES_HPP

// Where the elements that C# views name have moved to, so that a view made
// before an insertion, a growth or a relayout still finds its element.

#include "xbuffer_core.h"

#include <algorithm>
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

    // The offset now of what lay at `offset` at `version`, or XC_REMOVED or XC_FAILED.
    std::uint32_t follow(std::uint32_t offset, std::uint32_t version, std::uint32_t root_end) const noexcept {
        const std::uint32_t passed = version - first_;   // modulo 2^32, as the versions are
        // The root object never moves: its views end with the content, not with the steps kept here.
        if (offset < root_end) return std::uint32_t(steps_.size()) - passed <= since_replaced_ ? offset : XC_FAILED;
        if (passed > steps_.size()) return XC_FAILED;
        for (std::size_t i = passed; i < steps_.size() && offset != XC_REMOVED; ++i) offset = after(steps_[i], offset);
        return offset;
    }

    // The content is another one: no older view finds anything.
    void replaced(XCtl& c) noexcept {
        steps_.clear();
        ranges_.clear();
        dropped_ = 0;
        since_replaced_ = 0;
        first_ = ++c.version;
    }
    void moved(XCtl& c, std::uint32_t from, std::uint32_t bytes, std::int32_t shift) noexcept {
        if (bytes == 0) return;
        const Range step{from, from + bytes, shift};
        target = after(step, target);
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

    std::uint32_t after(const Range& step, std::uint32_t offset) const noexcept {
        const Range* range = &step;
        if (step.shift == many) {
            const Range* const begin = ranges_.data() + std::uint32_t(step.from - dropped_);
            const Range* const end = begin + step.to;
            range = std::upper_bound(begin, end, offset, [](std::uint32_t at, const Range& r) { return at < r.to; });
            if (range == end) return offset;
        }
        if (offset < range->from || offset >= range->to) return offset;
        return range->shift == gone ? XC_REMOVED : offset + std::uint32_t(range->shift);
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
        steps_.erase(steps_.begin(), steps_.begin() + std::ptrdiff_t(drop));
        ranges_.erase(ranges_.begin(), ranges_.begin() + std::ptrdiff_t(ranges));
        first_ += std::uint32_t(drop);
        dropped_ += std::uint32_t(ranges);
    }

    std::vector<Range> steps_, ranges_, next_;
    std::uint64_t since_replaced_ = 0;  // steps, dropped ones too; 64 bits: a content may see more than 2^32
    std::uint32_t dropped_ = 0;      // of ranges_, since the last replaced()
    std::uint32_t first_ = 0;        // the version before steps_[0]
    std::uint32_t next_target_ = 0;  // `target` in the relayout being written
    bool lost_ = false;
};

} // namespace xbuffer::csharp

#endif
