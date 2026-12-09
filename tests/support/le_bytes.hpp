#pragma once
// The little-endian bytes of an integer (the order of every XBuffer format),
// on any host: for tests that build or patch format bytes by hand.
#include <algorithm>
#include <cstring>
#include <string>

namespace xbuffer_test {
template <class V>
std::string le_bytes(V v) {
    std::string out(sizeof(V), '\0');
    std::memcpy(out.data(), &v, sizeof(V));
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    std::reverse(out.begin(), out.end());
#endif
    return out;
}
template <class V>
void le_store(void* p, V v) {
    const std::string bytes = le_bytes(v);
    std::memcpy(p, bytes.data(), sizeof(V));
}
} // namespace xbuffer_test
