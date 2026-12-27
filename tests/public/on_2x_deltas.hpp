// The interface of <xbuffer/ext/delta.hpp> over the deltas of 2.x, for test_deltas.cpp. Differences: INTENDED_DIFFERENCES.md.
#pragma once

#include "contrib/delta/xbuffer_delta.hpp"
#include "on_2x.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

namespace on_2x {

class XDeltaFrame {
public:
    XDeltaFrame(XStatus status, std::size_t size, bool whole = false, bool empty = false)
        : mSize(size), mStatus(status), mWhole(whole), mEmpty(empty) {}
    explicit operator bool() const { return bool(mStatus); }
    XStatus status() const { return mStatus; }
    std::size_t size() const { return mSize; }
    bool whole() const { return mWhole; }
    bool empty() const { return mEmpty; }

private:
    std::size_t mSize;
    XStatus mStatus;
    bool mWhole;
    bool mEmpty;
};

template <class T>
class XDeltaSender {
public:
    XDeltaFrame next(XBuffer<T>& buffer, std::string& out) {
        if (buffer.open()) {
            return {XErrc::busy, 0};
        }
        if (mPending.empty()) {
            // With the digest the receiver notices that somebody else changed its buffer.
            const auto stats = save_delta_into(buffer.inner(), mPending, mBase, ::xbuffer::XDeltaOptions{.digest = true});
            mWhole = stats.key;
        }
        out = std::exchange(mPending, {});
        return {XErrc::ok, out.size(), mWhole, out.empty()};
    }
    XDeltaFrame next_into(XBuffer<T>& buffer, std::span<std::byte> out) {
        std::string frame;
        const XDeltaFrame result = next(buffer, frame);
        if (result && frame.size() > out.size()) {
            mPending = std::move(frame);
            return {XErrc::no_space, mPending.size()};
        }
        std::copy_n(XBytes(frame).data(), frame.size(), out.data());
        return result;
    }
    XDeltaFrame whole(std::string& out) const {
        if (mBase.empty()) {
            return {XErrc::need_whole, 0};
        }
        mBase.key_delta_into(out, ::xbuffer::XDeltaOptions{.digest = true});
        return {XErrc::ok, out.size(), true};
    }
    void restart() { mBase.reset(); }
    template <class F>
    XStatus transact(XBuffer<T>& buffer, F&& f) {
        return on_2x::transact(buffer, std::forward<F>(f));
    }

private:
    ::xbuffer::XDeltaBaseline mBase;
    std::string mPending;
    bool mWhole = false;
};

template <class T>
class XDeltaReceiver {
public:
    XStatus apply(XBuffer<T>& buffer, XBytes frame, std::size_t limit) {
        if (buffer.open()) {
            return XErrc::busy;
        }
        if (frame.empty()) {
            return XErrc::ok;  // 2.x sends nothing when nothing changed
        }
        const ::xbuffer::XReceiver<::xbuffer::XLink::from_server> receiver(
            ::xbuffer::maximum_capacity(std::max<std::size_t>(limit, 4096)));
        const ::xbuffer::XDeltaCursor cursor = mCursor;
        auto before = buffer.inner().clone();
        const auto status = apply_delta(receiver, buffer.inner(), frame, mCursor);
        if (status) {
            return XErrc::ok;
        }
        buffer.inner() = std::move(before);
        mCursor = cursor;
        return detail::code_of(status.code());
    }

private:
    ::xbuffer::XDeltaCursor mCursor;
};

}  // namespace on_2x
