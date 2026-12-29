// verify(): a buffer has the content of the model, whichever way it is read or sent, and what the library made of its
// memory is right, as tests/format/checker.hpp sees it.
//
// The content of a message comes from content_of(), its type in the words of the checker from describe(const T*); game.hpp has
// both for the message that most tests use.
#pragma once

#include "../format/any_image.hpp"
#include "../format/checker.hpp"
#include "byte_order.hpp"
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

// The records for game::Marked are exchanged with players.
template <class T>
inline constexpr bool IS_MARKED = false;
template <template <class> class R>
inline constexpr bool IS_MARKED<R<game::Marked>> = true;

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
    return buffer.read([](const T& root) { return content_of(root); });
}

template <class T>
std::string packed(const lib::XBuffer<T>& buffer) {
    std::string message;
    EXPECT(buffer.pack(message));
    return message;
}

// What borrow() gives is an image of the content, and can be sent and received as it is.
template <class T>
void verify_image(const std::string_view image, const checker::Value& content) {
#if TEST_ON_2X
    (void)image, (void)content;
#else
    static const checker::Message TYPE = describe(static_cast<const T*>(nullptr));
    const std::string sent = to_wire<T>(std::string(image));
    const checker::Image seen = checker::check_image(TYPE, lib::fingerprint<T>(), sent, IS_MARKED<T>);
    EXPECT_THAT(seen.faults.empty(), seen.faults.empty() ? "" : seen.faults[0]);
    EXPECT(from_wire<T>(sent) == image);
    EXPECT(seen.content == content);
#endif
}

template <class T>
void verify_content(lib::XBuffer<T>& buffer, const checker::Value& content) {
    EXPECT(content_in(buffer) == content);
    const std::string message = packed(buffer);
    EXPECT(message.size() <= buffer.pack_room());
    const Aligned aligned(message);
    const auto view = lib::XReceiver<lib::XLink::untrusted>(LARGE_LIMIT).template view<T>(aligned.bytes());
    EXPECT(view && content_of(*view) == content);
#if !TEST_ON_2X
    static const checker::Message TYPE = describe(static_cast<const T*>(nullptr));
    EXPECT(checker::pack(TYPE, lib::fingerprint<T>(), content) == to_wire<T>(message));
#endif
    // The library writes the same bytes in two ways: a short one for a type that it knows, and one along the description of the
    // type, where there may not be room. The string of an earlier message is written over and grows on the way.
    std::vector<std::byte> exact(message.size());
    EXPECT(text_of(buffer.pack_into(exact)) == message);
    std::string earlier(message.size() - message.size() / 8, 'x');
    earlier.reserve(2 * buffer.pack_room());
    EXPECT(buffer.pack(earlier) && earlier == message);
    const lib::XWire wire = buffer.borrow();
    REQUIRE(wire);
    EXPECT(ON_2X || wire.size() == buffer.size_bytes());
    verify_image<T>(text_of(wire), content);
}
template <class T, class Model>
void verify(lib::XBuffer<T>& buffer, const Model& model) {
    verify_content(buffer, content_of(model));
}
#if !TEST_ON_2X
// An image of this content as no program of ours writes it, on a trusted link: checker::AnyImage.
template <class T>
void take_any_image(lib::XBuffer<T>& buffer, const checker::Value& content, Random& random) {
    static const checker::Message TYPE = describe(static_cast<const T*>(nullptr));
    const bool clean = IS_MARKED<T> && random() % 2 != 0;
    const std::string image = checker::AnyImage(TYPE, lib::fingerprint<T>(), random, clean).write(content);
    const checker::Image seen = checker::check_image(TYPE, lib::fingerprint<T>(), image, clean);
    REQUIRE(seen.faults.empty() && seen.content == content);
    EXPECT(lib::XReceiver<lib::XLink::trusted>(LARGE_LIMIT).load(buffer, from_wire<T>(image)));
}
#endif
// For content that no model has: all ways to read and send it agree.
template <class T>
void verify_itself(lib::XBuffer<T>& buffer) {
    verify_content(buffer, content_in(buffer));
}

}  // namespace test
