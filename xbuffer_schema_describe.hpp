#ifndef XBUFFER_SCHEMA_DESCRIBE_HPP
#define XBUFFER_SCHEMA_DESCRIBE_HPP

// XBUFFER_RECORD's __VA_ARGS__ walk needs the conforming preprocessor; MSVC's
// traditional one passes the list as one argument (the CMake targets add
// /Zc:preprocessor themselves).
#if defined(_MSC_VER) && !defined(__clang__) && (!defined(_MSVC_TRADITIONAL) || _MSVC_TRADITIONAL)
#error "XBuffer field lists need MSVC's conforming preprocessor: compile with /Zc:preprocessor"
#endif

// Field-list backend of the schema field interface (xbuffer_schema.hpp) and the
// macros that write the lists: XBUFFER_RECORD(T, m1, ...) and
// XBUFFER_RECORD_DERIVED(T, (Base1, ...), m1, ...). Rules, the compile-time
// completeness proof and the ordinary promise: docs/USER_GUIDE.md section 2.1.
// XBUFFER_RECORD also declares T ordinary (SHIFT path, stable erase, raw
// receive); XBUFFER_RECORD_DERIVED does not, so an XVector of such a record
// moves elements one at a time (an order book: about 1,000 instructions per
// inserted price level). Under C++26 reflection stays the backend and checks a
// written list against it; XBUFFER_SCHEMA_BACKEND_DESCRIBE=1 forces this backend
// there.

#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <unordered_map>
#include <variant>
#include <vector>

namespace xbuffer::schema {
    // description<T>: specialized by XBUFFER_RECORD, XBUFFER_RECORD_DERIVED and
    // for the library's own types.
    template <class T>
    struct description {
        static constexpr bool described = false;
        static constexpr bool ordinary = false;
    };

    // fields<T>: one nested struct per member of a described T (field_<name>),
    // written by the macros below.
    template <class T> struct fields;

    namespace describe_detail {
        // Member types a new user often writes that cannot be in an arena,
        // named in XBUFFER_RECORD's first error with what to use instead.
        enum class member_hint { none, pointer, string, sequence, map, optional, variant };
        template <class M> struct member_hint_of {
            static constexpr member_hint value =
                std::is_pointer_v<M> || std::is_member_pointer_v<M> ? member_hint::pointer : member_hint::none;
        };
        template <class E, std::size_t N> struct member_hint_of<E[N]> : member_hint_of<E> {};
        template <class E, std::size_t N> struct member_hint_of<std::array<E, N>> : member_hint_of<E> {};
        template <class... A> struct member_hint_of<std::basic_string<A...>> {
            static constexpr member_hint value = member_hint::string;
        };
        template <class... A> struct member_hint_of<std::basic_string_view<A...>> {
            static constexpr member_hint value = member_hint::string;
        };
        template <class... A> struct member_hint_of<std::vector<A...>> {
            static constexpr member_hint value = member_hint::sequence;
        };
        template <class E, std::size_t N> struct member_hint_of<std::span<E, N>> {
            static constexpr member_hint value = member_hint::sequence;
        };
        template <class... A> struct member_hint_of<std::map<A...>> {
            static constexpr member_hint value = member_hint::map;
        };
        template <class... A> struct member_hint_of<std::unordered_map<A...>> {
            static constexpr member_hint value = member_hint::map;
        };
        template <class... A> struct member_hint_of<std::optional<A...>> {
            static constexpr member_hint value = member_hint::optional;
        };
        template <class... A> struct member_hint_of<std::variant<A...>> {
            static constexpr member_hint value = member_hint::variant;
        };
        template <class... A> struct member_hint_of<std::unique_ptr<A...>> {
            static constexpr member_hint value = member_hint::pointer;
        };
        template <class... A> struct member_hint_of<std::shared_ptr<A...>> {
            static constexpr member_hint value = member_hint::pointer;
        };
        template <class M>
        inline constexpr member_hint member_hint_v = member_hint_of<std::remove_cv_t<M>>::value;

        template <class> struct member_pointer_traits;
        template <class C, class M> struct member_pointer_traits<M C::*> {
            using class_type = C;
            using type = M;
        };

#if defined(__has_builtin)
#if __has_builtin(__type_pack_element)
#define XBUFFER_SCHEMA_HAS_TYPE_PACK_ELEMENT 1
#endif
#endif
        template <std::size_t I, class... Ts>
#ifdef XBUFFER_SCHEMA_HAS_TYPE_PACK_ELEMENT
        using type_at = __type_pack_element<I, Ts...>;
#else
        using type_at = std::tuple_element_t<I, std::tuple<Ts...>>;
#endif

        template <class... Bases> struct bases {};

        template <class T, bool Ordinary, class Bases, class... Fields> struct record;
        template <class T, bool Ordinary, class... B, class... F>
        struct record<T, Ordinary, bases<B...>, F...> {
            static constexpr bool described = true;
            static constexpr bool ordinary = Ordinary;
            static constexpr std::size_t base_count = sizeof...(B);
            static constexpr std::size_t member_count = sizeof...(F);
            template <std::size_t I> using base = type_at<I, B...>;
            template <std::size_t I> using member = type_at<I, F...>;
        };

        // ---- completeness proof ---------------------------------------------
        // Converts to any non-array type; only in unevaluated requires-expressions.
        struct any_init {
            template <class U> operator U() const noexcept;
        };

        // Initializer-clauses one member takes in T{...}: a C array is filled by
        // brace elision (any_init cannot become an array), anything else takes one.
        template <class M> consteval std::size_t init_clauses() {
            if constexpr (std::is_array_v<M>) return std::extent_v<M> * init_clauses<std::remove_extent_t<M>>();
            else return 1;
        }

        template <class T, std::size_t... I>
        consteval bool brace_init_with(std::index_sequence<I...>) {
            return requires { T{((void)I, any_init{})...}; };
        }

        template <class D>
        consteval std::size_t expected_clauses() {
            return []<std::size_t... I>(std::index_sequence<I...>) {
                return D::base_count + (init_clauses<typename D::template member<I>::type>() + ... + 0);
            }(std::make_index_sequence<D::member_count>{});
        }

        // One readable error per member of a type that cannot be in an
        // arena (the instantiation context names it). Checked where a type
        // enters an arena or the wire (explain_member_types), not by
        // XBUFFER_RECORD.
        template <class Field, member_hint H>
        struct member_type_check {
            static_assert(H != member_hint::pointer,
                "XBuffer: a member (fields<Record>::field_<member> above) or a container's element holds a "
                "pointer or smart pointer; an arena holds no addresses: store an index or id");
            static_assert(H != member_hint::string,
                "XBuffer: a member (fields<Record>::field_<member> above) or a container's element is a "
                "std::string or std::string_view: use XString");
            static_assert(H != member_hint::sequence,
                "XBuffer: a member (fields<Record>::field_<member> above) or a container's element is a "
                "std::vector or std::span; use XVector");
            static_assert(H != member_hint::map,
                "XBuffer: a member (fields<Record>::field_<member> above) or a container's element is a "
                "std::map or std::unordered_map; use XMap (or XSet)");
            static_assert(H != member_hint::optional,
                "XBuffer: a member (fields<Record>::field_<member> above) or a container's element is a "
                "std::optional; use xbuffer::XOptional<T>");
            static_assert(H != member_hint::variant,
                "XBuffer: a member (fields<Record>::field_<member> above) or a container's element is a "
                "std::variant; use xbuffer::XVariant<...>");
            static constexpr bool value = H == member_hint::none;
        };

        template <class T>
        consteval bool fields_belong_to() {
            using D = description<T>;
            return []<std::size_t... I>(std::index_sequence<I...>) {
                return (std::is_same_v<typename D::template member<I>::class_type, T> && ...);
            }(std::make_index_sequence<D::member_count>{});
        }

        template <class T>
        consteval bool offsets_ascending() {
            using D = description<T>;
            return []<std::size_t... I>(std::index_sequence<I...>) {
                const std::size_t begin[] = {D::template member<I>::offset..., 0};
                const std::size_t end[] = {(D::template member<I>::offset +
                                            sizeof(typename D::template member<I>::type))..., 0};
                for (std::size_t i = 1; i < D::member_count; ++i)
                    if (begin[i] < end[i - 1]) return false;  // overlap, duplicate or out of order
                return true;
            }(std::make_index_sequence<D::member_count>{});
        }

        // Exact coverage: T{any x E} is valid and T{any x (E + 1)} is not.
        template <class T>
        consteval bool covers_all_members() {
            if constexpr (!std::is_aggregate_v<T>) return false;
            else {
                constexpr std::size_t e = expected_clauses<description<T>>();
                return brace_init_with<T>(std::make_index_sequence<e>{}) &&
                       !brace_init_with<T>(std::make_index_sequence<e + 1>{});
            }
        }

        template <class T>
        consteval bool fixed_underlying_type() {
            return requires { T{std::underlying_type_t<T>{}}; };
        }
    } // namespace describe_detail
} // namespace xbuffer::schema

namespace xbuffer {
    // Named field accessors of a record proxy (xbuffer_proxy.hpp):
    // XBUFFER_RECORD and XBUFFER_RECORD_DERIVED specialize it with one member
    // function per field, so `u.hp()` is `u.field<&T::hp>()`. Self is the
    // record proxy, Next the rest of the chain (base accessors, then the
    // proxy's state); each level derives from Next, so a nearer name hides a
    // farther one. Works on MSVC and without exceptions.
    template <class T, class Self, class Next>
    struct XRecordAccess;
} // namespace xbuffer

// ---- macros ------------------------------------------------------------------

// Applies macro(T, x) to each x, each result preceded by a comma. A field
// list holds at most 256 members: Clang stops at its fold-expression nesting
// limit of 256 (GCC expands up to 342). USER_GUIDE section 5.1.
#define XBUFFER_SCHEMA_DETAIL_PARENS ()
#define XBUFFER_SCHEMA_DETAIL_EXPAND(...) XBUFFER_SCHEMA_DETAIL_EXPAND4(XBUFFER_SCHEMA_DETAIL_EXPAND4(XBUFFER_SCHEMA_DETAIL_EXPAND4(XBUFFER_SCHEMA_DETAIL_EXPAND4(__VA_ARGS__))))
#define XBUFFER_SCHEMA_DETAIL_EXPAND4(...) XBUFFER_SCHEMA_DETAIL_EXPAND3(XBUFFER_SCHEMA_DETAIL_EXPAND3(XBUFFER_SCHEMA_DETAIL_EXPAND3(XBUFFER_SCHEMA_DETAIL_EXPAND3(__VA_ARGS__))))
#define XBUFFER_SCHEMA_DETAIL_EXPAND3(...) XBUFFER_SCHEMA_DETAIL_EXPAND2(XBUFFER_SCHEMA_DETAIL_EXPAND2(XBUFFER_SCHEMA_DETAIL_EXPAND2(XBUFFER_SCHEMA_DETAIL_EXPAND2(__VA_ARGS__))))
#define XBUFFER_SCHEMA_DETAIL_EXPAND2(...) XBUFFER_SCHEMA_DETAIL_EXPAND1(XBUFFER_SCHEMA_DETAIL_EXPAND1(XBUFFER_SCHEMA_DETAIL_EXPAND1(XBUFFER_SCHEMA_DETAIL_EXPAND1(__VA_ARGS__))))
#define XBUFFER_SCHEMA_DETAIL_EXPAND1(...) __VA_ARGS__
#define XBUFFER_SCHEMA_DETAIL_FOR_EACH(macro, T, ...)                          \
    __VA_OPT__(XBUFFER_SCHEMA_DETAIL_EXPAND(XBUFFER_SCHEMA_DETAIL_FOR_EACH_HELPER(macro, T, __VA_ARGS__)))
#define XBUFFER_SCHEMA_DETAIL_FOR_EACH_HELPER(macro, T, a1, ...)               \
    , macro(T, a1)                                                             \
    __VA_OPT__(XBUFFER_SCHEMA_DETAIL_FOR_EACH_AGAIN XBUFFER_SCHEMA_DETAIL_PARENS (macro, T, __VA_ARGS__))
#define XBUFFER_SCHEMA_DETAIL_FOR_EACH_AGAIN() XBUFFER_SCHEMA_DETAIL_FOR_EACH_HELPER
// The same without the commas.
#define XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN(macro, T, ...)                    \
    __VA_OPT__(XBUFFER_SCHEMA_DETAIL_EXPAND(XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN_HELPER(macro, T, __VA_ARGS__)))
#define XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN_HELPER(macro, T, a1, ...)         \
    macro(T, a1)                                                               \
    __VA_OPT__(XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN_AGAIN XBUFFER_SCHEMA_DETAIL_PARENS (macro, T, __VA_ARGS__))
#define XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN_AGAIN() XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN_HELPER
#define XBUFFER_SCHEMA_DETAIL_UNPAREN(...) __VA_ARGS__

#if defined(__GNUC__) || defined(__clang__)
#define XBUFFER_SCHEMA_DETAIL_OFFSETOF(T, m) __builtin_offsetof(T, m)
// offsetof in a record with members in both a base and the derived class is
// conditionally-supported; GCC, Clang and MSVC support it without virtual
// bases (an aggregate has none).
#define XBUFFER_SCHEMA_DETAIL_OFFSETOF_BEGIN                                   \
    _Pragma("GCC diagnostic push") _Pragma("GCC diagnostic ignored \"-Winvalid-offsetof\"")
#define XBUFFER_SCHEMA_DETAIL_OFFSETOF_END _Pragma("GCC diagnostic pop")
#else
#define XBUFFER_SCHEMA_DETAIL_OFFSETOF(T, m) offsetof(T, m)
#define XBUFFER_SCHEMA_DETAIL_OFFSETOF_BEGIN
#define XBUFFER_SCHEMA_DETAIL_OFFSETOF_END
#endif

// The member's name after macro expansion (std::array's member is named
// through a macro).
#define XBUFFER_SCHEMA_DETAIL_STR(m) #m

// One described member of class C: its type (from &C::m, so a misspelt name
// does not compile), offsetof, and access by name. obj.m is the access
// reflection's obj.[:m:] is; a member pointer (obj.*p) does not always
// optimize the same (GCC 16).
#define XBUFFER_SCHEMA_DETAIL_NAMED_FIELD(C, m)                                \
    struct field_##m {                                                         \
        using class_type = typename ::xbuffer::schema::describe_detail:: \
            member_pointer_traits<decltype(&C::m)>::class_type;                \
        using type = typename ::xbuffer::schema::describe_detail:: \
            member_pointer_traits<decltype(&C::m)>::type;                      \
        static constexpr bool is_bit_field = false;                            \
        static constexpr ::std::size_t offset = XBUFFER_SCHEMA_DETAIL_OFFSETOF(C, m); \
        static constexpr ::std::string_view name = XBUFFER_SCHEMA_DETAIL_STR(m); \
        template <class Obj>                                                   \
        XBUFFER_DETAIL_INLINE static constexpr decltype(auto) get(Obj&& obj) noexcept { \
            return (static_cast<Obj&&>(obj).m);                                \
        }                                                                      \
    };

// The named accessor of member m: a proxy of it (see XRecordAccess).
#define XBUFFER_SCHEMA_DETAIL_ACCESSOR(C, m)                                  \
    XBUFFER_DETAIL_INLINE auto m() const noexcept {                            \
        return static_cast<const XBufferSelf_&>(*this).template field<&C::m>(); \
    }

#define XBUFFER_SCHEMA_DETAIL_ACCESSORS(T, ...)                                \
    template <class XBufferSelf_, class XBufferNext_>                          \
    struct xbuffer::XRecordAccess<T, XBufferSelf_, XBufferNext_> : XBufferNext_ { \
        using XBufferNext_::XBufferNext_;                                      \
        XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN(XBUFFER_SCHEMA_DETAIL_ACCESSOR, T, __VA_ARGS__) \
    };

#define XBUFFER_SCHEMA_DETAIL_FIELD_OF(T, m) ::xbuffer::schema::fields<T>::field_##m

#define XBUFFER_SCHEMA_DETAIL_DESCRIPTION(T, ordinary, BASES, ...)              \
    XBUFFER_SCHEMA_DETAIL_OFFSETOF_BEGIN                                       \
    template <> struct xbuffer::schema::fields<T> {               \
        XBUFFER_SCHEMA_DETAIL_FOR_EACH_PLAIN(XBUFFER_SCHEMA_DETAIL_NAMED_FIELD, T, __VA_ARGS__) \
    };                                                                         \
    XBUFFER_SCHEMA_DETAIL_OFFSETOF_END                                         \
    template <> struct xbuffer::schema::description<T>            \
        : ::xbuffer::schema::describe_detail::record<T, ordinary, \
              ::xbuffer::schema::describe_detail::bases<XBUFFER_SCHEMA_DETAIL_UNPAREN BASES> \
              XBUFFER_SCHEMA_DETAIL_FOR_EACH(XBUFFER_SCHEMA_DETAIL_FIELD_OF, T, __VA_ARGS__)> {}; \
    XBUFFER_SCHEMA_DETAIL_ACCESSORS(T, __VA_ARGS__)

#define XBUFFER_SCHEMA_DETAIL_COMPLETE(macro, T)                               \
    static_assert(::std::is_class_v<T> && !::std::is_union_v<T>,              \
        macro "(" #T ", ...): " #T " must be a class type, not a union");      \
    static_assert(::std::is_aggregate_v<T>,                                    \
        macro "(" #T ", ...): " #T " must be an aggregate (no user-declared "  \
        "constructors, no private or protected members, no virtual functions)"); \
    static_assert(::xbuffer::schema::describe_detail::fields_belong_to<T>(), \
        macro "(" #T ", ...): list only members declared in " #T " itself; "   \
        "name base classes in XBUFFER_RECORD_DERIVED(" #T ", (Base...), ...)"); \
    static_assert(::xbuffer::schema::describe_detail::offsets_ascending<T>(), \
        macro "(" #T ", ...): list every member once, in declaration order "   \
        "(members must not overlap)");                                         \
    static_assert(::xbuffer::schema::describe_detail::covers_all_members<T>(), \
        macro "(" #T ", ...): the list does not name every non-static data "   \
        "member of " #T ", or " #T " has a base class (XBUFFER_RECORD_DERIVED)");

// XBUFFER_SCHEMA_DETAIL_REFLECTION_CHECK is defined by the active backend,
// XBUFFER_CHECK_GLOBAL_NAMESPACE_ and XBUFFER_SCHEMA_DETAIL_ORDINARY (the
// ordinary-record declaration) by xbuffer_registration.hpp.
#define XBUFFER_RECORD(T, ...)                                                 \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_RECORD")                          \
    XBUFFER_SCHEMA_DETAIL_DESCRIPTION(T, true, (), __VA_ARGS__)                \
    XBUFFER_SCHEMA_DETAIL_COMPLETE("XBUFFER_RECORD", T)                        \
    XBUFFER_SCHEMA_DETAIL_REFLECTION_CHECK("XBUFFER_RECORD", T)                \
    XBUFFER_SCHEMA_DETAIL_ORDINARY(T)

#define XBUFFER_RECORD_DERIVED(T, BASES, ...)                                  \
    XBUFFER_CHECK_GLOBAL_NAMESPACE_("XBUFFER_RECORD_DERIVED")                  \
    XBUFFER_SCHEMA_DETAIL_DESCRIPTION(T, false, BASES, __VA_ARGS__)            \
    XBUFFER_SCHEMA_DETAIL_COMPLETE("XBUFFER_RECORD_DERIVED", T)                \
    XBUFFER_SCHEMA_DETAIL_REFLECTION_CHECK("XBUFFER_RECORD_DERIVED", T)

#if !XBUFFER_SCHEMA_REFLECTION
// ---- the interface, answered from the field lists ------------------------------
namespace xbuffer::schema {
    template <class T>
    inline constexpr bool is_described_v = description<std::remove_cv_t<T>>::described;

    // XBUFFER_RECORD takes aggregate classes only (an aggregate is never
    // polymorphic). Without reflection nothing is known about the members of
    // the rest, so the walks answer "not admitted" for them instead of asking
    // for a field list that cannot be written.
    template <class T>
    inline constexpr bool is_undescribable_v =
        (std::is_union_v<std::remove_cv_t<T>> ||
         (std::is_class_v<std::remove_cv_t<T>> && !std::is_aggregate_v<std::remove_cv_t<T>>)) &&
        !is_described_v<T>;

    namespace describe_detail {
        template <class T, bool = description<T>::described>
        struct of {
            using type = description<T>;
        };
        // Not a record: a std type or a pointer, also as a container's element
        // (XVector<std::string>), is told what to use instead. <set> is not
        // included for it; a set is a class with a key_type and no mapped_type.
        template <class T>
        struct of<T, false> : member_type_check<T, member_hint_v<T>> {
            static constexpr bool is_set = !std::is_aggregate_v<T> && requires { typename T::key_type; } &&
                                           !requires { typename T::mapped_type; };
            static_assert(!is_set, "XBuffer: std::set and std::unordered_set cannot be in a buffer: use XSet");
            static_assert(is_set || member_hint_v<T> != member_hint::none,
                "XBuffer: this record has no field list. Add XBUFFER_RECORD(T, members...) "
                "(or XBUFFER_RECORD_DERIVED) at global scope after its definition; "
                "tools/describe_dump prints the line. See the instantiation context for T.");
            using type = description<T>;
        };
        template <class T> using of_t = typename of<std::remove_cv_t<T>>::type;
    } // namespace describe_detail

    template <class T>
    inline constexpr std::size_t base_count_v = describe_detail::of_t<T>::base_count;

    template <class T>
    inline constexpr std::size_t member_count_v = describe_detail::of_t<T>::member_count;

    template <class T, std::size_t I>
    using member_t = typename describe_detail::of_t<T>::template member<I>;

    template <class T, std::size_t I>
    using member_type_t = typename member_t<T, I>::type;

    template <class T, std::size_t I>
    using base_t = typename describe_detail::of_t<T>::template base<I>;

    // An aggregate has no virtual base.
    template <class T, std::size_t I>
    inline constexpr bool base_is_virtual_v = false;

    namespace describe_detail {
        // Is every base and member of T trivial for Trait? Then T's implicit
        // special member would be trivial too, and a nontrivial one is
        // user-provided.
        template <template <class> class Trait, class T, std::size_t... I>
        consteval bool bases_trivial(std::index_sequence<I...>) {
            return (Trait<typename of_t<T>::template base<I>>::value && ...);
        }
        template <template <class> class Trait, class T, std::size_t... I>
        consteval bool members_trivial(std::index_sequence<I...>) {
            return (Trait<typename of_t<T>::template member<I>::type>::value && ...);
        }
        template <template <class> class Trait, class T>
        consteval bool user_provided() {
            return bases_trivial<Trait, T>(std::make_index_sequence<of_t<T>::base_count>{}) &&
                   members_trivial<Trait, T>(std::make_index_sequence<of_t<T>::member_count>{}) &&
                   !Trait<T>::value;
        }
    } // namespace describe_detail

    // Without reflection these are promises, checked where traits can tell.
    // Asked only for a record declared ordinary, which promises no
    // user-provided destructor and no user-declared special member. A
    // user-provided destructor or assignment is caught when every base and
    // member is trivial for it, and stays a promise when one is not (an
    // XString, say).
    template <class T>
    consteval bool implicit_lifetime_aggregate() {
        if constexpr (!std::is_aggregate_v<T> || !is_described_v<T>) return false;
        else return !describe_detail::user_provided<std::is_trivially_destructible, T>();
    }

    template <class T>
    consteval bool only_implicit_special_members() {
        if constexpr (!implicit_lifetime_aggregate<T>()) return false;
        else return !describe_detail::user_provided<std::is_trivially_copy_assignable, T>() &&
                    !describe_detail::user_provided<std::is_trivially_move_assignable, T>();
    }
} // namespace xbuffer::schema

#define XBUFFER_SCHEMA_DETAIL_REFLECTION_CHECK(macro, T)
#endif // !XBUFFER_SCHEMA_REFLECTION

#endif // XBUFFER_SCHEMA_DESCRIBE_HPP
