#ifndef XBUFFER_CSHARP_TESTS_CHANGES_HPP
#define XBUFFER_CSHARP_TESTS_CHANGES_HPP

// xc_changed against XDeltaChanges, which tests/test_delta_changes.cpp compares
// with a copy of the content: every container, element and field of a message.

#include "edits.hpp"
#include "../../../experimental/xbuffer_delta_changes.hpp"

#include <set>

namespace edits {

// f(node, path) for a value and everything in it.
template <class T, class F>
void nodes(const T& v, const std::string& path, F& f) {
    f(v, path);
    if constexpr (detail::is_delta_container_v<T> || std::is_array_v<T> || detail::schema_names::is_std_array<T>::value) {
        std::size_t i = 0;
        for (const auto& e : v) nodes(e, path + "[" + std::to_string(i++) + "]", f);
    } else if constexpr (detail::is_xoptional_v<T>) {
        if (v.has_value()) nodes(*v, path + "?", f);
    } else if constexpr (std::is_same_v<T, XString> || detail::is_xvariant_v<T> || detail::is_spare_v<T>) {
    } else if constexpr (requires { v.first; v.second; }) {
        nodes(v.first, path + ".key", f);
        nodes(v.second, path + ".value", f);
    } else if constexpr (std::is_class_v<T>) {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (nodes(schema::member_t<T, I>::get(v), path + "." + std::to_string(I), f), ...);
        }(std::make_index_sequence<schema::member_count_v<T>>{});
    }
}

struct Changed {
    XDeltaChanges mine;
    std::set<std::string> since;   // what `mine` said, of each delta since xc_clear_changes
    bool all = true;
    int exact = 0, together = 0;   // comparisons after one delta, and after several

    template <class T>
    void check(Both<T>& to, const std::string& delta, const XDeltaCursor& cursor, Rng& rng) {
        CHECK(mine.read(to.cpp, delta, cursor));
        all = all || mine.everything();
        const bool one = since.empty();
        const bool ask = rng() % 4 != 0;
        to.cpp.read([&](const T& root) {
            auto look = [&](const auto& v, const std::string& path) {
                if (mine.touches(v)) since.insert(path);
                if (!ask) return;
                using V = std::remove_cvref_t<decltype(v)>;
                std::uint32_t end = 0;
                const bool theirs = xc_changed(to.c, to.offset(&v), sizeof(V), 1, 0, &end) == 0;
                CHECK(end == 1);
                CHECK(all ? theirs : one ? theirs == mine.touches(v) : theirs || since.count(path) == 0);
                if constexpr (detail::is_delta_container_v<V>) {
                    if (v.size() == 0) return;
                    std::vector<std::uint32_t> all_of, some;
                    const std::uint32_t first = to.offset(&*v.begin()), stride = sizeof(typename V::value_type);
                    for (std::uint32_t i = 0; (i = xc_changed(to.c, first, stride, v.size(), i, &end)) != v.size(); i = end) {
                        CHECK(i < end && end <= v.size());
                        for (; i != end; ++i) some.push_back(i);
                    }
                    CHECK(end == v.size());
                    for (std::uint32_t i = 0; i < v.size(); ++i)
                        if (xc_changed(to.c, first + i * stride, stride, 1, 0, &end) == 0) all_of.push_back(i);
                    CHECK(some == all_of);
                }
            };
            nodes(root, "", look);
        });
        if (ask && !all) ++(one ? exact : together);
        if (rng() % 4 != 0) clear(to);
    }
    template <class T>
    void clear(Both<T>& to) {
        xc_clear_changes(to.c);
        since.clear();
        all = false;
        std::uint32_t end = 0;
        CHECK(xc_changed(to.c, XWIRE_PAYLOAD_BEGIN, sizeof(T), 1, 0, &end) == 1);
    }
    // Another message took the place of the content.
    template <class T>
    void replaced(Both<T>& to) {
        std::uint32_t end = 0;
        CHECK(xc_changed(to.c, XWIRE_PAYLOAD_BEGIN, sizeof(T), 1, 0, &end) == 0);
        all = true;
    }
};

} // namespace edits

#endif
