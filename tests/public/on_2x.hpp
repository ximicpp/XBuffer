// The interface of include/xbuffer over 2.x, for the tests in this directory: they were written and tried on 2.x before the
// new library could run them, and still compare the two. Containers are those of 2.x as they are; only calls that both have
// under different names are translated here. INTENDED_DIFFERENCES.md lists what the new library does differently.
#pragma once

#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The results of the new library, in the namespace on_2x.
#define xbuffer on_2x
#include "../../include/xbuffer/status.hpp"
#undef xbuffer

namespace on_2x {

using ::xbuffer::XMap;
using ::xbuffer::XOptional;
using ::xbuffer::XSpare;
using ::xbuffer::XString;
using ::xbuffer::XVector;

namespace detail {

inline XErrc code_of(::xbuffer::XErrc code) {
    using Old = ::xbuffer::XErrc;
    switch (code) {
        case Old::ok:
            return XErrc::ok;
        case Old::bad_magic:
        case Old::unsupported_version:
        case Old::root_type_mismatch:
        case Old::schema_mismatch:
            return XErrc::wrong_type;
        case Old::capacity_exceeded:
            return XErrc::over_limit;
        case Old::out_of_storage:
        case Old::host_allocation_failed:
            return XErrc::no_memory;
        case Old::invalid_state:
        case Old::borrowed:
            return XErrc::busy;
        case Old::invalid_argument:
            return XErrc::misaligned;  // view() only
        case Old::delta_base_mismatch:
        case Old::digest_mismatch:
            return XErrc::need_whole;
        default:
            return XErrc::damaged;
    }
}

}  // namespace detail

enum class XLink : std::uint8_t { trusted, untrusted };

template <class T>
class XBuffer {
public:
    using Inner = ::xbuffer::XBuffer<T>;

    XBuffer() : XBuffer(std::size_t{1} << 28) {}
    explicit XBuffer(std::size_t limit) : mLimit(limit), mInner(make(limit)) {}
    XBuffer(XBuffer&& other) noexcept
        : mLimit(other.mLimit), mInner(std::exchange(other.mInner, make(other.mLimit))), mOpen(other.mOpen) {}
    XBuffer& operator=(XBuffer&& other) noexcept {
        if (this != &other) {
            mLimit = other.mLimit;
            mInner = std::exchange(other.mInner, make(other.mLimit));
        }
        return *this;
    }

    template <class F>
    XStatus edit(F&& f) {
        const bool outer = std::exchange(mOpen, true);
        struct Close {
            bool& open;
            bool before;
            ~Close() { open = before; }
        } close{mOpen, outer};
        return finish(mInner.edit(std::forward<F>(f)));
    }
    template <class F>
    std::invoke_result_t<F, const T&> read(F&& f) const {
        return std::forward<F>(f)(mInner.plain_root());
    }
    XWire borrow() {
        if (mOpen) {
            return XWire(XErrc::busy);
        }
        mInner.save_verified_into(mScratch);
        return XWire(XBytes(mScratch));
    }
    XStatus pack(std::string& out) const {
        if (mOpen) {
            return XErrc::busy;
        }
        const_cast<Inner&>(mInner).save_compact_into(out, ::xbuffer::XCompactOptions{.slack_div = 0});
        return XErrc::ok;
    }
    XStatus pack(std::vector<std::byte>& out) const {
        std::string bytes;
        const XStatus status = pack(bytes);
        if (status) {
            const auto view = XBytes(bytes);
            out.assign(view.data(), view.data() + view.size());
        }
        return status;
    }
    XWire pack_into(std::span<std::byte> out) const {
        std::string bytes;
        if (const XStatus status = pack(bytes); !status) {
            return XWire(status.code());
        }
        if (bytes.size() > out.size()) {
            return XWire(XErrc::no_space, bytes.size());
        }
        std::copy_n(XBytes(bytes).data(), bytes.size(), out.data());
        return XWire(XBytes(out.data(), bytes.size()));
    }
    std::size_t pack_room() const { return size_bytes() + 64; }
    XStatus copy_from(const XBuffer& other) {
        if (mOpen || other.mOpen) {
            return XErrc::busy;
        }
        if (this != &other) {
            const std::size_t limit = mLimit;
            mInner = other.mInner.clone();
            set_limit(limit);
        }
        return XErrc::ok;
    }
    XStatus clear() {
        if (mOpen) {
            return XErrc::busy;
        }
        mInner.reset();
        return XErrc::ok;
    }
    XStatus reserve(std::size_t bytes) {
        if (mOpen) {
            return XErrc::busy;
        }
        if (bytes > mLimit) {
            return XErrc::over_limit;
        }
        const std::size_t have = mInner.accessible_bytes();
        return bytes <= have || mInner.grow(bytes - mInner.raw().get_size()) ? XErrc::ok : XErrc::no_memory;
    }
    std::size_t limit() const { return mLimit; }
    void set_limit(std::size_t limit) {
        mLimit = limit;
        (void)mInner.set_maximum_capacity(std::max<std::size_t>(limit, mInner.accessible_bytes()));
    }
    std::size_t size_bytes() const { return mInner.raw().get_size(); }

    // For the rest of this file.
    Inner& inner() { return mInner; }
    const Inner& inner() const { return mInner; }
    bool open() const { return mOpen; }

private:
    static Inner make(std::size_t limit) {
        const std::size_t least = std::max<std::size_t>(limit, 4096);
        return Inner::create(1024, ::xbuffer::maximum_capacity(std::min(least, std::size_t{1} << 30)));
    }
    XStatus finish(bool ok) {
        const XErrc code = ok ? XErrc::ok : detail::code_of(mInner.error());
        mInner.clear_error();
        return code;
    }

    std::size_t mLimit;
    Inner mInner;
    std::string mScratch;
    bool mOpen = false;
};

template <class T>
class XView {
public:
    explicit operator bool() const { return bool(mStatus); }
    XStatus status() const { return mStatus; }
    const T* operator->() const { return mRoot; }
    const T& operator*() const { return *mRoot; }

private:
    template <XLink L>
    friend class XReceiver;

    const T* mRoot = nullptr;
    XStatus mStatus = XErrc::wrong_type;
};

template <class T>
class XIncoming {
public:
    explicit operator bool() const { return bool(mStatus); }
    XStatus status() const { return mStatus; }
    std::byte* data() { return mBytes.data(); }
    std::size_t size() const { return mBytes.size(); }
    XStatus commit(XBuffer<T>& target) { return commit(target, mBytes.size()); }
    XStatus commit(XBuffer<T>& target, std::size_t actual) {
        if (!mCommit) {
            return XErrc::wrong_type;
        }
        if (actual > mBytes.size()) {
            return XErrc::damaged;
        }
        const XStatus status = mCommit(target, XBytes(mBytes.data(), actual), mLimit);
        if (status) {
            *this = {};
            mStatus = XErrc::wrong_type;
        }
        return status;
    }

private:
    template <XLink L>
    friend class XReceiver;

    std::vector<std::byte> mBytes;
    XStatus (*mCommit)(XBuffer<T>&, XBytes, std::size_t) = nullptr;
    std::size_t mLimit = 0;
    XStatus mStatus;
};

template <XLink L>
class XReceiver {
public:
    explicit XReceiver(std::size_t limit) : mLimit(limit) {}
    std::size_t limit() const { return mLimit; }

    template <class T>
    XStatus load(XBuffer<T>& target, XBytes message) const {
        return load_into(target, message, mLimit);
    }
    template <class T>
    XView<T> view(XBytes message) const {
        XView<T> result;
        if (const XErrc error = refused(message, mLimit); error != XErrc::ok) {
            result.mStatus = error;
            return result;
        }
        auto view = inner(mLimit).template view<T>(message);
        if (view) {
            result.mRoot = &**view;
            result.mStatus = XErrc::ok;
        } else {
            result.mStatus = detail::code_of(view.error().code);
        }
        return result;
    }
    template <class T>
    XIncoming<T> prepare(XBuffer<T>& reuse, std::size_t bytes) const {
        XIncoming<T> result;
        if (reuse.open()) {
            result.mStatus = XErrc::busy;
        } else if (bytes > mLimit) {
            result.mStatus = XErrc::over_limit;
        } else {
            (void)reuse.clear();
            result.mBytes.resize(bytes);
            result.mCommit = &load_into<T>;
            result.mLimit = mLimit;
        }
        return result;
    }

private:
    static constexpr auto LINK = L == XLink::trusted ? ::xbuffer::XLink::server_peer : ::xbuffer::XLink::from_client;
    static auto inner(std::size_t limit) {
        return ::xbuffer::XReceiver<LINK>(::xbuffer::maximum_capacity(std::max<std::size_t>(limit, 4096)));
    }
    // 2.x has other codes for these.
    static XErrc refused(XBytes message, std::size_t limit) {
        return message.size() < 32 ? XErrc::damaged : message.size() > limit ? XErrc::over_limit : XErrc::ok;
    }
    // 2.x empties the target when a message is refused, the new library leaves it alone.
    template <class T>
    static XStatus load_into(XBuffer<T>& target, XBytes message, std::size_t limit) {
        if (target.open()) {
            return XErrc::busy;
        }
        if (const XErrc error = refused(message, limit); error != XErrc::ok) {
            return error;
        }
        const std::size_t own = target.limit();
        typename XBuffer<T>::Inner received;
        const auto status = inner(limit).reload(received, message);
        if (!status) {
            return detail::code_of(status.code());
        }
        target.inner() = std::move(received);
        target.set_limit(own);
        return XErrc::ok;
    }

    std::size_t mLimit;
};

// A transaction as a copy that is put back.
class XWriter {
public:
    template <class T>
    T& write(const T& value) {
        return const_cast<T&>(value);
    }
    template <class T>
    T& append(const XVector<T>& vector) {
        return write(vector).emplace_back();
    }
    template <class T, class At>
    T& insert(const XVector<T>& vector, At at) {
        auto& list = write(vector);
        const auto index = static_cast<std::uint32_t>(at - vector.begin());
        list.emplace_back();
        for (std::uint32_t i = list.size() - 1; i != index; --i) {
            list.swap(i, i - 1);
        }
        return list[index];
    }
    template <class T, class At>
    void erase(const XVector<T>& vector, At at) {
        write(vector).erase(at);
    }
    template <class T, class P>
    void erase_if(const XVector<T>& vector, P predicate) {
        using ::xbuffer::erase_if;
        erase_if(write(vector), predicate);
    }
    template <class K, class V, class Q>
    V& entry(const XMap<K, V>& map, const Q& key) {
        return write(map)[key];
    }
    template <class K, class V, class Q>
    bool erase(const XMap<K, V>& map, const Q& key) {
        return write(map).erase(key) != 0;
    }
};

template <class T, class F>
XStatus transact(XBuffer<T>& buffer, F&& f) {
    if (buffer.open()) {
        return XErrc::busy;
    }
    struct PutBack {  // also when the function throws
        XBuffer<T>& buffer;
        typename XBuffer<T>::Inner before;
        bool keep = false;
        ~PutBack() {
            if (!keep) {
                buffer.inner() = std::move(before);
            }
        }
    } change{buffer, buffer.inner().clone()};
    bool keep = false;
    const XStatus status = buffer.edit([&](T& root) {
        XWriter writer;
        keep = f(std::as_const(root), writer);
    });
    change.keep = keep && status;
    return keep ? status : XStatus(XErrc::refused);
}

}  // namespace on_2x

namespace lib = on_2x;
#define TEST_MESSAGE XBUFFER_REGISTER_SCHEMA_NAME
#define TEST_CLIENT_MESSAGE(T, NAME) \
    XBUFFER_REGISTER_SCHEMA_NAME(T, NAME) \
    XBUFFER_CLIENT_VISIBLE(T)
