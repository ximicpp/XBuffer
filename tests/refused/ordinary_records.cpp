// Must not compile: XBUFFER_ORDINARY_RECORDS (C++26) on a record that is not an ordinary one.
#include "xbuffer.hpp"

#include <cstdint>

namespace orf {
struct Base { std::int64_t id{}; };
struct Tag {};
#if defined(CASE_base)
struct Record : Base { xbuffer::XString name; };
#elif defined(CASE_bit_field)
struct Record { std::uint32_t flags : 3; std::uint32_t level : 29; xbuffer::XString name; };
#elif defined(CASE_overlap)   // tag shares storage with id
struct Record { [[no_unique_address]] Tag tag; std::int64_t id{}; xbuffer::XString name; };
#else
#error "define one CASE_<case>"
#endif
} // namespace orf

XBUFFER_ORDINARY_RECORDS(orf::Record)

int main() { return 0; }
