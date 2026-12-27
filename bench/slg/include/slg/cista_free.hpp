// Frees what a deserialized cista object moved to the heap.
//
// An object that cista deserialized in place owns nothing, and its containers move to the heap when they grow past their
// deserialized size. A vector that did not move does not destroy its elements, so destroying the object does not reach
// those. After v0.16 cista got cista::free_self_allocated for this. Here is the same walk, children first, with the
// recurse() of v0.16. cista has the MIT license (Felix Gündling).
#pragma once
#include <cista/mode.h>
#include <cista/serialization.h>

namespace slg::cista_free {

struct Ctx {
    static constexpr auto const MODE = cista::mode::NONE;
    template <class T> void add_checked(T&&) {}
};

template <class T> void release(T*) {}
template <class T, template <class> class Ptr, bool Indexed, class S>
void release(cista::basic_vector<T, Ptr, Indexed, S>* el) { el->deallocate(); }
template <class Ptr> void release(cista::generic_string<Ptr>* el) { el->reset(); }
template <class Ptr> void release(cista::basic_string<Ptr>* el) { release(static_cast<cista::generic_string<Ptr>*>(el)); }

template <class T> void walk(Ctx& c, T* el) {
    using cista::recurse;
    recurse(c, el, [&](auto* entry) { walk(c, entry); });
    release(el);
}

template <class T> void free_self_allocated(T* el) {
    Ctx c;
    walk(c, el);
}

} // namespace slg::cista_free
