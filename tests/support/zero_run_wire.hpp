#ifndef XBUFFER_TEST_ZERO_RUN_WIRE_HPP
#define XBUFFER_TEST_ZERO_RUN_WIRE_HPP

// Zero-run wires for the tests. A 2.0.0 sender emits them
// (XWireEmission::zero_runs, removed from the library after 2.0.0), so every
// receiver keeps accepting them; the tests build them here with that sender's
// writer, from a dense wire. Include it by its bare name with tests/support on
// the include path.

#include "xbuffer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace xbuffer_test {

// The zero-run form of `dense`, a dense wire (no extent table, its size the
// image size): every zero run of at least 64 bytes is skipped through the
// extent table. A run is found from a 64-byte aligned all-zero block and
// extended word by word on both sides, and never starts before offset 48 (the
// header and the first word after it stay). Images below 4 KiB, or where the
// sparse form would save less than max(256 B, 1/16 of the image), stay dense
// (`dense` is returned as it is). Every extent but the first holds at least
// one nonzero word.
inline std::string zero_run_wire(const std::string& dense) {
    xbuffer::XWireHeader header;
    if (dense.size() < sizeof(header)) return dense;
    std::memcpy(&header, dense.data(), sizeof(header));
    const auto used = static_cast<std::size_t>(header.used_bytes);
    if (header.extent_count != 0 || dense.size() != used || used % 8u != 0 || used < 4096) return dense;
    const char* image = dense.data();
    auto word = [&](std::size_t at) {
        std::uint64_t w;
        std::memcpy(&w, image + at, sizeof(w));
        return w;
    };
    auto block_zero = [&](std::size_t block) {
        std::uint64_t w[8];
        std::memcpy(w, image + block * 64u, sizeof(w));
        return ((w[0] | w[1]) | (w[2] | w[3]) | (w[4] | w[5]) | (w[6] | w[7])) == 0;
    };
    std::vector<std::uint32_t> table;  // offset, size pairs
    auto emit = [&](std::size_t begin, std::size_t end) {
        table.push_back(static_cast<std::uint32_t>(begin));
        table.push_back(static_cast<std::uint32_t>(end - begin));
    };
    std::size_t cursor = xbuffer::XWIRE_PAYLOAD_BEGIN, skipped = 0;
    const std::size_t blocks = used / 64u;
    for (std::size_t b = 0; b < blocks;) {
        if (word(b * 64u) != 0 || !block_zero(b)) { ++b; continue; }
        std::size_t start = b * 64u;
        while (start > cursor && word(start - 8u) == 0) start -= 8u;
        std::size_t e = b + 1u;
        while (e < blocks && block_zero(e)) ++e;
        std::size_t stop = e * 64u;
        while (stop < used && word(stop) == 0) stop += 8u;
        if (start < xbuffer::XWIRE_PAYLOAD_BEGIN + 8u) start = xbuffer::XWIRE_PAYLOAD_BEGIN + 8u;
        if (stop - start >= 64u) {
            emit(cursor, start);
            skipped += stop - start;
            cursor = stop;
        }
        // The block holding `stop` has a nonzero word at `stop`.
        b = stop / 64u + 1u;
    }
    if (table.empty()) return dense;
    if (cursor < used) emit(cursor, used);
    const std::size_t extents = table.size() / 2u;
    const std::size_t stored = used - skipped + extents * 8u;
    if (used - stored < (std::max)(std::size_t(256), used / 16u)) return dense;
    header.extent_count = static_cast<std::uint32_t>(extents);
    std::string out(reinterpret_cast<const char*>(&header), sizeof(header));
    out.append(reinterpret_cast<const char*>(table.data()), table.size() * sizeof(std::uint32_t));
    for (std::size_t i = 0; i < extents; ++i) out.append(image + table[2 * i], table[2 * i + 1]);
    return out;
}

// buf's wire in the zero-run form: its dense wire through zero_run_wire. For
// an XUntypedBuffer pass the root type: save_zero_runs<T>(buf).
template <class T = void, class Buffer>
std::string save_zero_runs(Buffer& buf) {
    constexpr xbuffer::XSaveOptions dense{.emission = xbuffer::XWireEmission::dense};
    if constexpr (std::is_void_v<T>)
        return zero_run_wire(buf.save_verified(dense));
    else
        return zero_run_wire(buf.template save_verified<T>(dense));
}

}  // namespace xbuffer_test

#endif
