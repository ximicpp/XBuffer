// What the programs measure: include/xbuffer. subject_2x.hpp gives 2.x the same functions.
#pragma once

#include <xbuffer/xbuffer.hpp>

#include <cstddef>
#include <cstring>
#include <string>
#include <utility>

namespace bench {

inline constexpr std::size_t LIMIT = std::size_t{1} << 28;

template <class T>
class Object {
public:
    // Room for a message of `bytes`; without it the buffer starts empty.
    explicit Object(std::size_t bytes = 0) : mBuffer(LIMIT) {
        if (bytes != 0) {
            check(bool(mBuffer.reserve(bytes)));
        }
    }

    template <class F>
    void edit(F&& f) {
        check(bool(mBuffer.edit(std::forward<F>(f))));
    }
    // f(in, root), where in[field] is what a program changes a field through that is not a number.
    template <class F>
    void change(F&& f) {
        f(mBuffer, *mBuffer);
    }
    template <class F>
    auto read(F&& f) const {
        return mBuffer.read(std::forward<F>(f));
    }
    void clear() { check(bool(mBuffer.clear())); }
    void copy_from(const Object& other) { check(bool(mBuffer.copy_from(other.mBuffer))); }
    std::size_t image_bytes() const { return mBuffer.size_bytes(); }

    // Between servers: the image, which the receiver goes on changing.
    void send(std::string& out) {
        const xbuffer::XWire wire = mBuffer.borrow();
        check(bool(wire));
        out.resize(wire.size());   // like 2.x, which copies without the detour through std::string::assign()
        std::memcpy(out.data(), wire.data(), wire.size());
    }
    bool load(const std::string& message) {
        return bool(xbuffer::XReceiver<xbuffer::XLink::trusted>(LIMIT).load(mBuffer, message));
    }
    // To and from players: the compact form, checked as a whole.
    void pack(std::string& out) const { check(bool(mBuffer.pack(out))); }
    bool load_checked(const std::string& message) {
        return bool(xbuffer::XReceiver<xbuffer::XLink::untrusted>(LIMIT).load(mBuffer, message));
    }

    xbuffer::XBuffer<T>& buffer() { return mBuffer; }

private:
    static void check(bool ok) {
        if (!ok) [[unlikely]] {
            fail("a call of the library");
        }
    }

    xbuffer::XBuffer<T> mBuffer;
};

template <class T, class R>
void append(xbuffer::XVector<T>& vector, R&& elements) {
    vector.append(std::forward<R>(elements));
}

// Reads a message where it lies: from a server, and packed from anywhere.
template <class T, class F>
auto view_image(const std::string& message, F&& f) {
    const auto view = xbuffer::XReceiver<xbuffer::XLink::trusted>(LIMIT).template view<T>(message);
    need(bool(view), "view");
    return f(*view);
}
template <class T, class F>
auto view_packed(const std::string& message, F&& f) {
    const auto view = xbuffer::XReceiver<xbuffer::XLink::untrusted>(LIMIT).template view<T>(message);
    need(bool(view), "view");
    return f(*view);
}

}  // namespace bench

#define BENCH_MESSAGE XBUFFER_MESSAGE
#define BENCH_CLIENT_MESSAGE XBUFFER_CLIENT_MESSAGE
