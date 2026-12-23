#ifndef XBUFFER_CSHARP_TESTS_RECEIVE_HPP
#define XBUFFER_CSHARP_TESTS_RECEIVE_HPP

// A message received by XBuffer<T> and by the C interface: the same verdict,
// and the same content or none.

#include "edits.hpp"

namespace edits {

inline constexpr std::uint32_t large = 1u << 26;

template <class R>
std::uint32_t code(const R& result) {
    return result ? 0u : std::uint32_t(result.error().code);
}

template <class T>
void check_received(Both<T>& to, std::uint32_t verdict, std::uint32_t theirs) {
    CHECK(verdict == theirs);
    CHECK(to.same());
    CHECK((to.c->rootEnd != 0) == to.cpp.has_root());
}

// `in_place`: by prepare and commit.
template <class T>
std::uint32_t receive(Both<T>& to, const std::string& wire, bool full, bool in_place) {
    XReceiver<XLink::from_server> rx(maximum_capacity(large));
    const std::uint32_t bytes = std::uint32_t(wire.size());
    doing(full ? "a checked message" : "a message", bytes, in_place);
    std::uint32_t verdict, theirs;
    if (in_place) {
        const auto room = full ? rx.template prepare<XCheck::full>(to.cpp, bytes) : rx.template prepare<XCheck::admit>(to.cpp, bytes);
        void* const at = xc_prepare(to.c, bytes, full);
        CHECK(bool(room) == (at != nullptr) && (room || code(room) == to.c->error));
        CHECK(to.c->rootEnd == 0);
        if (!room) return code(room);
        if (bytes != 0) {
            std::memcpy(room->data(), wire.data(), bytes);
            std::memcpy(at, wire.data(), bytes);
        }
        verdict = code(full ? rx.template commit<XCheck::full>(to.cpp, bytes) : rx.template commit<XCheck::admit>(to.cpp, bytes));
        theirs = xc_commit(to.c, bytes, full);
    } else {
        verdict = code(full ? rx.template reload<XCheck::full>(to.cpp, wire) : rx.template reload<XCheck::admit>(to.cpp, wire));
        theirs = xc_load(to.c, wire.data(), bytes, full);
    }
    check_received(to, verdict, theirs);
    return verdict;
}

// Deltas from one sender: `mine` for C++, `theirs` for the C interface.
template <class T>
std::uint32_t apply(Both<T>& to, const std::string& mine, const std::string& theirs, XDeltaCursor& cursor, bool full) {
    XReceiver<XLink::from_server> rx(maximum_capacity(large));
    doing(full ? "a checked delta" : "a delta", std::uint32_t(mine.size()));
    const std::uint32_t verdict = code(full ? rx.template apply_delta<XCheck::full>(to.cpp, mine, cursor)
                                            : rx.template apply_delta<XCheck::admit>(to.cpp, mine, cursor));
    check_received(to, verdict, xc_apply(to.c, theirs.data(), std::uint32_t(theirs.size()), full));
    return verdict;
}

} // namespace edits

#endif
