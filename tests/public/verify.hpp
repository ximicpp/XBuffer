// verify(): a buffer has the content of the model, whichever way it is read or sent, and what the library made of its
// memory is right, as tests/format/checker.hpp sees it.
//
// The content of a message comes from content_of(), its type in the words of the checker from describe(const T*); game.hpp has
// both for the message that most tests use.
#pragma once

#include "../format/any_image.hpp"
#include "../format/checker.hpp"
#include "game.hpp"
#include "support.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace test {

inline constexpr std::size_t LARGE_LIMIT = std::size_t{1} << 26;
using Trusted = lib::XReceiver<lib::XLink::trusted>;
using Untrusted = lib::XReceiver<lib::XLink::untrusted>;

// The records for game::Marked are exchanged with players.
template <class T>
inline constexpr bool IS_MARKED = false;
template <template <class> class R>
inline constexpr bool IS_MARKED<R<game::Marked>> = true;

template <class T>
const checker::Message& type_of() {
    static const checker::Message TYPE = describe(static_cast<const T*>(nullptr));
    return TYPE;
}

// A message at an address that view() takes.
class Aligned {
public:
    explicit Aligned(std::string_view message) : mBytes((message.size() + 7) / 8), mSize(message.size()) {
        std::copy(message.begin(), message.end(), reinterpret_cast<char*>(mBytes.data()));
    }
    std::span<const std::byte> bytes() const { return std::as_bytes(std::span(mBytes)).first(mSize); }

private:
    std::vector<std::uint64_t> mBytes;
    std::size_t mSize;
};

inline std::string_view text_of(lib::XBytes bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

template <class T>
checker::Value content_in(const lib::XBuffer<T>& buffer) {
    return content_of(lib::XConstSpace(buffer), *buffer);
}
template <class T>
checker::Value content_in(const lib::XView<T>& view) {
    return content_of(lib::XConstSpace(view), *view);
}

// The first place at which two messages differ, for a failure.
inline std::string difference(std::string_view a, std::string_view b) {
    const std::size_t size = std::min(a.size(), b.size());
    std::size_t at = 0;
    while (at != size && a[at] == b[at]) {
        ++at;
    }
    return "sizes " + std::to_string(a.size()) + " and " + std::to_string(b.size()) + ", the same up to " + std::to_string(at);
}

// A buffer over its limit gives its bytes all the same.
inline bool has_bytes(lib::XStatus status) { return status || status.code() == lib::XErrc::over_limit; }

template <class T>
std::string packed(const lib::XBuffer<T>& buffer) {
    std::string message;
    EXPECT(has_bytes(buffer.pack(message)));
    return message;
}
template <class T>
std::string borrowed(lib::XBuffer<T>& buffer) {
    const lib::XWire wire = buffer.borrow();
    EXPECT(has_bytes(wire.status()));
    return std::string(text_of(wire));
}

// What borrow() gives is an image of the content, and can be sent and received as it is. Returns what the checker has seen.
template <class T>
checker::Image verify_image(const std::string_view image, const checker::Value& content) {
    checker::Image seen = checker::check_image(type_of<T>(), lib::fingerprint<T>(), image, IS_MARKED<T>);
    EXPECT_THAT(seen.faults.empty(), seen.faults.empty() ? "" : seen.faults[0]);
    EXPECT(seen.content == content);
    return seen;
}

// Everything that does not change the buffer: reading it, and its compact form.
template <class T>
void verify_packed(const lib::XBuffer<T>& buffer, const checker::Value& content) {
    EXPECT(content_in(buffer) == content);
    const std::string message = packed(buffer);
    EXPECT(message.size() <= buffer.pack_room());
    const Aligned aligned(message);
    const auto view = Untrusted(std::max(LARGE_LIMIT, message.size())).template view<T>(aligned.bytes());
    EXPECT(view && content_in(view) == content);
    const std::string expected = checker::pack(type_of<T>(), lib::fingerprint<T>(), content);
    EXPECT_THAT(expected == message, difference(expected, message));
    // The library writes the same bytes in two ways: a short one for a type that it knows, and one along the description of the
    // type, where there may not be room. The string of an earlier message is written over and grows on the way.
    std::vector<std::byte> exact(message.size());
    const lib::XWire wire = buffer.pack_into(exact);
    EXPECT(has_bytes(wire.status()) && text_of(wire) == message);
    std::string earlier(message.size() - message.size() / 8, 'x');
    earlier.reserve(2 * buffer.pack_room());
    EXPECT(has_bytes(buffer.pack(earlier)) && earlier == message);
}
// And its image. All references into the buffer end.
template <class T>
checker::Image verify_content(lib::XBuffer<T>& buffer, const checker::Value& content) {
    verify_packed(buffer, content);
    const std::string image = borrowed(buffer);
    EXPECT(image.size() == buffer.size_bytes());
    return verify_image<T>(image, content);
}
template <class T, class Model>
checker::Image verify(lib::XBuffer<T>& buffer, const Model& model) {
    return verify_content(buffer, content_of(model));
}
// For content that no model has: all ways to read and send it agree.
template <class T>
checker::Image verify_itself(lib::XBuffer<T>& buffer) {
    return verify_content(buffer, content_in(buffer));
}

// An image of this content as no program of ours writes it, on a trusted link: checker::AnyImage.
template <class T>
std::string any_image(const checker::Value& content, Random& random) {
    const bool clean = IS_MARKED<T> && random() % 2 != 0;
    const std::string image = checker::AnyImage(type_of<T>(), lib::fingerprint<T>(), random, clean).write(content);
    const checker::Image seen = checker::check_image(type_of<T>(), lib::fingerprint<T>(), image, clean);
    REQUIRE(seen.faults.empty() && seen.content == content);
    return image;
}
template <class T>
void take_any_image(lib::XBuffer<T>& buffer, const checker::Value& content, Random& random) {
    EXPECT(Trusted(LARGE_LIMIT).load(buffer, any_image<T>(content, random)));
}

}  // namespace test
