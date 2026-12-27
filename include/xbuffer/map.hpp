// XMap: entries inside a buffer, sorted by their key. A new key moves the entries behind it, so it ends references to them.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/string.hpp>
#include <xbuffer/type.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace xbuffer {

// Integers and enums are ordered by their number, strings by their bytes, records field by field.
template <class K, class V>
class XMap {
    static_assert(image::IS_KEY<K>,
                  "XMap: a key is an integer, an enum, an XString, or a record of integers and enums");

public:
    struct Entry {
        const K first;
        V second;
    };
    using key_type = K;
    using mapped_type = V;
    using value_type = Entry;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using reference = Entry&;
    using const_reference = const Entry&;
    using iterator = Entry*;
    using const_iterator = const Entry*;
    // Any text finds a string key.
    using key_argument = std::conditional_t<std::is_same_v<K, XString>, std::string_view, const K&>;

    constexpr XMap() noexcept = default;
    XMap& operator=(const XMap& other);

    V& operator[](key_argument key);  // the value of the key; a new entry with V{} if there is none
    Entry* find(key_argument key) noexcept;  // end() if there is none
    const Entry* find(key_argument key) const noexcept;
    bool contains(key_argument key) const noexcept;
    bool erase(key_argument key) noexcept;  // was there an entry?
    template <class P>
        requires(std::is_same_v<P, Entry*> || std::is_same_v<P, const Entry*>)
    Entry* erase(P at) noexcept;  // the entry behind it

    Entry* begin() noexcept;
    const Entry* begin() const noexcept;
    Entry* end() noexcept;
    const Entry* end() const noexcept;

    std::uint32_t size() const noexcept;
    bool empty() const noexcept;
    void reserve(std::size_t count);
    void clear() noexcept;

private:
    XMap(const XMap&) noexcept = default;  // private: a container cannot leave its buffer

    image::Head mHead;
};

}  // namespace xbuffer
