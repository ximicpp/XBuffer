#ifndef XBUFFER_SCHEMA_HPP
#define XBUFFER_SCHEMA_HPP

// The only way the library asks about the shape of a record. A backend answers:
// xbuffer_schema_reflect.hpp (C++26 reflection) or xbuffer_schema_describe.hpp (field lists).
// Interface (namespace xbuffer::schema):
//   base_count_v<T>, base_t<T, I>          direct bases, declaration order
//   base_is_virtual_v<T, I>
//   member_count_v<T>                      non-static data members, declaration order
//   member_t<T, I>                         ::type, ::offset (bytes), ::is_bit_field, ::name,
//                                          ::get(obj) -> obj's member I (any access)
//   member_type_t<T, I>
//   is_described_v<T>                      the backend can describe T
//   is_undescribable_v<T>                  a union or non-aggregate class without a field list:
//                                          opaque, not admitted
//   implicit_lifetime_aggregate<T>()       aggregate without a user-provided destructor
//   only_implicit_special_members<T>()

#include <cstddef>

#include "xbuffer_config.hpp"

// Reflection answers when the compiler has it, unless XBUFFER_SCHEMA_BACKEND_DESCRIBE=1.
// GCC 16 defines __cpp_impl_reflection; the P2996 Clang fork answers __has_feature(reflection).
#if defined(__cpp_impl_reflection)
#define XBUFFER_SCHEMA_COMPILER_REFLECTION 1
#elif defined(__has_feature)
#if __has_feature(reflection)
#define XBUFFER_SCHEMA_COMPILER_REFLECTION 1
#endif
#endif

#if defined(XBUFFER_SCHEMA_COMPILER_REFLECTION) && \
    !(defined(XBUFFER_SCHEMA_BACKEND_DESCRIBE) && XBUFFER_SCHEMA_BACKEND_DESCRIBE)
#define XBUFFER_SCHEMA_REFLECTION 1
#else
#define XBUFFER_SCHEMA_REFLECTION 0
#endif

#include "xbuffer_schema_describe.hpp"
#if XBUFFER_SCHEMA_REFLECTION
#include "xbuffer_schema_reflect.hpp"
#endif

#endif // XBUFFER_SCHEMA_HPP
