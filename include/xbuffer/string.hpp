// XString: text inside a buffer. Up to 10 characters lie in the record itself, longer ones in a block of the message.
// docs/rewrite/API.md, "Containers", has the rules that all four containers share.
#pragma once

#include <xbuffer/format.hpp>
#include <xbuffer/type.hpp>

#include <compare>
#include <cstdint>
#include <string_view>

namespace xbuffer {

class XString {
public:
    constexpr XString() noexcept = default;

    // The text may be a part of this very string.
    XString& operator=(const XString& other);
    XString& operator=(std::string_view text);
    void assign(std::string_view text);
    void append(std::string_view text);
    void clear() noexcept;

    std::string_view view() const noexcept;
    operator std::string_view() const noexcept;
    const char* c_str() const noexcept;  // ends with a zero; shorter than size() if the text itself has one
    std::uint32_t size() const noexcept;
    bool empty() const noexcept;

    // Bytes compared as unsigned numbers, then the lengths: the order of a map's keys.
    friend bool operator==(const XString& a, const XString& b) noexcept;
    friend bool operator==(const XString& a, std::string_view b) noexcept;
    friend std::strong_ordering operator<=>(const XString& a, const XString& b) noexcept;
    friend std::strong_ordering operator<=>(const XString& a, std::string_view b) noexcept;

private:
    XString(const XString&) noexcept = default;  // private: a container cannot leave its buffer

    image::Head mHead;
};

}  // namespace xbuffer
