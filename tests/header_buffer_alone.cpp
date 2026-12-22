// A program's shared header may include only xbuffer_buffer.hpp. A file that
// stops there and uses no container still compiles: nothing in the header may
// need the rest of xbuffer.hpp by itself.
#include "xbuffer_buffer.hpp"

struct HeaderAlone { std::uint32_t id{}; xbuffer::XString name; xbuffer::XVector<std::uint32_t> values; };

std::size_t header_alone(const HeaderAlone& value) { return value.id + value.name.size() + value.values.size(); }
