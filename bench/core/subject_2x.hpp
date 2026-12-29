// What the programs measure against: XBuffer 2.x, from the root of a checkout of afee66e2.
#pragma once

#define BENCH_2X 1

#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace bench {

inline constexpr std::size_t LIMIT = std::size_t{1} << 28;
using Space = const Direct;
using ConstSpace = Direct;

struct Fields {
    template <class X>
    X& operator[](X& field) const noexcept {
        return field;
    }
};

template <class T>
class Object {
public:
    // 1 KiB is a small slot of 2.x.
    explicit Object(std::size_t bytes = 0)
        : mBuffer(xbuffer::XBuffer<T>::create(std::max<std::size_t>(bytes, 1024), xbuffer::maximum_capacity(LIMIT))) {}

    template <class F>
    void edit(F&& f) {
        const Direct direct;
        if (!mBuffer.edit([&](T& root) { f(direct, root); })) [[unlikely]] {
            fail(mBuffer.error_message());
        }
    }
    // f(in, root), where in[field] is the field itself.
    template <class F>
    void change(F&& f) {
        const Fields in;
        edit([&](T& root) { f(in, root); });
    }
    template <class F>
    void round(F&& f) {
        edit(std::forward<F>(f));
    }
    template <class F>
    auto read(F&& f) const {
        return mBuffer.read([&](const T& root) { return f(Direct(), root); });
    }
    void clear() { mBuffer.reset(); }
    void copy_from(const Object& other) { other.mBuffer.clone_into(mBuffer); }
    std::size_t image_bytes() const { return mBuffer.raw().get_size(); }

    void send(std::string& out) { mBuffer.save_verified_into(out); }
    bool load(const std::string& message) {
        static xbuffer::XReceiver<xbuffer::XLink::server_peer> receiver(xbuffer::maximum_capacity(LIMIT));
        return bool(receiver.reload(mBuffer, message));
    }
    void pack(std::string& out) { mBuffer.save_compact_into(out, xbuffer::XCompactOptions{.slack_div = 0}); }
    bool load_checked(const std::string& message) {
        mBuffer.raw().template reload_verified<T>(message);
        return mBuffer.ok();
    }

    xbuffer::XBuffer<T>& buffer() { return mBuffer; }

private:
    xbuffer::XBuffer<T> mBuffer;
};

template <class T, class R>
void append(xbuffer::XVector<T>& vector, R&& elements) {
    vector.append_range(std::forward<R>(elements));
}

template <xbuffer::XLink L, class T, class F>
auto view_over(const std::string& message, F&& f) {
    static const xbuffer::XReceiver<L> receiver(xbuffer::maximum_capacity(LIMIT));
    const auto view = receiver.template view<T>(message);
    need(bool(view), "view");
    return f(Direct(), **view);
}
template <class T, class F>
auto view_image(const std::string& message, F&& f) {
    return view_over<xbuffer::XLink::server_peer, T>(message, std::forward<F>(f));
}
template <class T, class F>
auto view_packed(const std::string& message, F&& f) {
    return view_over<xbuffer::XLink::from_client, T>(message, std::forward<F>(f));
}

}  // namespace bench

#define BENCH_MESSAGE XBUFFER_REGISTER_SCHEMA_NAME
#define BENCH_CLIENT_MESSAGE(T, NAME) \
    XBUFFER_REGISTER_SCHEMA_NAME(T, NAME) \
    XBUFFER_CLIENT_VISIBLE(T)
