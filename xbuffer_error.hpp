#pragma once
// Error codes and the non-throwing result types shared by every XBuffer
// header (the exception switch is in xbuffer_config.hpp). C++17.
#include "xbuffer_config.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace xbuffer {

// What went wrong, independent of how it is reported. Receive entries report
// the same code (and message) whether they throw or return it.
enum class XErrc : std::uint16_t {
    ok = 0,
    // Wire framing: header, tables and section lengths.
    bad_magic = 1,                 // not an XBuffer wire
    unsupported_version = 2,       // another wire format version
    truncated = 3,                 // shorter than the wire header
    unsupported_flags = 4,
    root_type_mismatch = 5,
    schema_mismatch = 6,
    size_mismatch = 7,             // used size or a section length disagrees with the header
    root_offset_out_of_bounds = 8,
    invalid_extent_table = 9,
    incomplete_input = 10,         // a direct receive did not deliver what it announced
    delta_base_mismatch = 11,      // a delta for another state than the replica holds (ask for a key delta)
    // Payload verification.
    invalid_payload = 32,          // the structural graph check rejected the payload
    root_mismatch = 33,            // no root at the declared offset, or a non-normalized extent
    invalid_payload_header = 34,   // the 40-byte image header is malformed
    digest_mismatch = 35,          // a delta's result differs from the sender's digest
    // Limits and resources.
    capacity_exceeded = 64,        // more than the maximum capacity (or the format limit)
    out_of_storage = 65,           // the arena or its OS storage could not provide memory
    host_allocation_failed = 66,   // the host allocator failed (std::bad_alloc)
    // Usage.
    invalid_argument = 96,
    invalid_state = 97,            // not valid in the object's current state
    length_error = 98,
    no_root = 99,                  // typed access to a buffer without a verified root
    borrowed = 100,                // the buffer would move while a pin scope (read/edit) is open
    stale = 101,                   // a proxy of a buffer that is gone or whose content was replaced
    out_of_range = 102,            // a write through a proxy that names no element (index or key)
    aborted = 103,                 // a transaction's function asked for its rollback (returned false)
    unspecified = 255,
};

inline const char* to_string(XErrc code) noexcept {
    switch (code) {
        case XErrc::ok: return "ok";
        case XErrc::bad_magic: return "bad_magic";
        case XErrc::unsupported_version: return "unsupported_version";
        case XErrc::truncated: return "truncated";
        case XErrc::unsupported_flags: return "unsupported_flags";
        case XErrc::root_type_mismatch: return "root_type_mismatch";
        case XErrc::schema_mismatch: return "schema_mismatch";
        case XErrc::size_mismatch: return "size_mismatch";
        case XErrc::root_offset_out_of_bounds: return "root_offset_out_of_bounds";
        case XErrc::invalid_extent_table: return "invalid_extent_table";
        case XErrc::incomplete_input: return "incomplete_input";
        case XErrc::delta_base_mismatch: return "delta_base_mismatch";
        case XErrc::invalid_payload: return "invalid_payload";
        case XErrc::root_mismatch: return "root_mismatch";
        case XErrc::invalid_payload_header: return "invalid_payload_header";
        case XErrc::digest_mismatch: return "digest_mismatch";
        case XErrc::capacity_exceeded: return "capacity_exceeded";
        case XErrc::out_of_storage: return "out_of_storage";
        case XErrc::host_allocation_failed: return "host_allocation_failed";
        case XErrc::invalid_argument: return "invalid_argument";
        case XErrc::invalid_state: return "invalid_state";
        case XErrc::length_error: return "length_error";
        case XErrc::no_root: return "no_root";
        case XErrc::borrowed: return "borrowed";
        case XErrc::stale: return "stale";
        case XErrc::out_of_range: return "out_of_range";
        case XErrc::aborted: return "aborted";
        case XErrc::unspecified: return "unspecified";
    }
    return "unknown";
}

class XException : public std::runtime_error {
public:
    XException(XErrc code, const std::string& what) : std::runtime_error(what), code_(code) {}
    XException(XErrc code, const char* what) : std::runtime_error(what), code_(code) {}
    explicit XException(const std::string& what) : std::runtime_error(what) {}
    explicit XException(const char* what) : std::runtime_error(what) {}
    XErrc code() const noexcept { return code_; }

private:
    XErrc code_ = XErrc::unspecified;
};

namespace detail {
inline constexpr const char* arena_failure_message = "XBuffer arena allocation failed";
// create() with a first size above its maximum.
inline constexpr const char* initial_size_message =
    "XBuffer: the initial size is larger than the maximum capacity; raise maximum_capacity(n) or start smaller";
// An allocation past the buffer's maximum_capacity, or a container, string
// or block past the payload limit (XErrc::capacity_exceeded).
inline constexpr const char* capacity_failure_message =
    "XBuffer allocation exceeds maximum_capacity or the payload limit of 2 GiB - 8 bytes; "
    "raise the maximum (set_maximum_capacity) or shed freed space (relayout)";
// A string or container with content that is no part of a buffer (a local
// record, XErrc::invalid_state).
inline constexpr const char* unbound_failure_message =
    "a container, or a string of more than 10 bytes, cannot hold content outside a buffer; "
    "add the element first (auto& x = v.emplace_back()) and fill it there";
// A maximum capacity (or a payload) above XBufferCore::MAX_PAYLOAD.
inline constexpr const char* payload_limit_message =
    "XBuffer maximum capacity exceeds the payload limit of 2 GiB - 8 bytes "
    "(XBufferCore::MAX_PAYLOAD; offsets inside a payload are 32-bit)";

// What a buffer's recorded failure means and what to do instead, for a
// failure that came without a sentence of its own (error_message()).
XBUFFER_DETAIL_COLD inline const char* failure_advice(XErrc code) noexcept {
    switch (code) {
        case XErrc::ok: return "";
        case XErrc::capacity_exceeded: return capacity_failure_message;
        case XErrc::out_of_storage:
            return "the storage is full, and a plain reference outside edit() cannot get more: write in edit(f) or "
                   "through root(); with XGrowPolicy::Explicit use edit(f, expected_growth) or grow(); or no "
                   "memory is left";
        case XErrc::borrowed:
            return "the open pin scope (edit, read, build) has used up its storage, and the content may not move "
                   "inside it; clear_error() and run the scope again (its end makes room), or use "
                   "edit(f, expected_growth)";
        case XErrc::stale:
            return "a write through a proxy of content the buffer has replaced since (load, reset, clone_into, key "
                   "delta); take a new proxy from root()";
        case XErrc::out_of_range:
            return "a write through a proxy that names no element; check the index against size(), the key with "
                   "contains(), an XOptional with has_value() or an XVariant with holds<T>(), or add it first";
        case XErrc::invalid_argument:
            return "the operation refuses its argument (a NaN key; assign_sorted() input that is not strictly "
                   "ascending); correct the input";
        case XErrc::invalid_state:
            return "not possible in the buffer's present state; inside transact() write through its proxies, "
                   "without edit(), build() or a change of storage";
        case XErrc::no_root:
            return "the buffer has no root of this type: nothing was created or received in it yet, or its last "
                   "receive failed; create() or load() one, receive into it (XReceiver), or start with reset()";
        case XErrc::host_allocation_failed:
            return "the host allocator is out of memory; free some, clear_error() and run the operation again";
        case XErrc::unspecified:
            return "an exception that is not XBuffer's left the operation (a comparison or conversion of yours)";
        default: return to_string(code);
    }
}
} // namespace detail

class XBadAlloc : public XException {
public:
    XBadAlloc() : XException(XErrc::out_of_storage, detail::arena_failure_message) {}
    explicit XBadAlloc(const std::string& what) : XException(XErrc::out_of_storage, what) {}
    XBadAlloc(XErrc code, const std::string& what) : XException(code, what) {}
};

// A failure reported without an exception: the code and the message the
// throwing entry would have thrown.
struct XError {
    XErrc code = XErrc::ok;
    std::string message;
};

// The code of a library exception (what a try_* entry reports for it).
inline XErrc error_code_of(const XException& e) noexcept { return e.code(); }
inline XErrc error_code_of(const std::bad_alloc&) noexcept { return XErrc::host_allocation_failed; }
inline XErrc error_code_of(const std::invalid_argument&) noexcept { return XErrc::invalid_argument; }
inline XErrc error_code_of(const std::length_error&) noexcept { return XErrc::length_error; }
inline XErrc error_code_of(const std::exception&) noexcept { return XErrc::unspecified; }

// Called for a failure that cannot be returned in a build without
// exceptions; it must not return (the library aborts if it does). Engines
// install their crash reporter here. Unused when exceptions are on.
using XFatalHandler = void (*)(XErrc code, const char* message);

namespace detail {
inline std::atomic<XFatalHandler>& fatal_handler_slot() noexcept {
    static std::atomic<XFatalHandler> handler{nullptr};
    return handler;
}
} // namespace detail

inline XFatalHandler set_fatal_handler(XFatalHandler handler) noexcept {
    return detail::fatal_handler_slot().exchange(handler);
}

namespace detail {
// Without a handler the failure is written to stderr before the abort, so
// a crash always says what went wrong.
[[noreturn]] inline void fatal(XErrc code, const char* message) noexcept {
    if (auto* handler = fatal_handler_slot().load()) handler(code, message);
    std::fprintf(stderr, "XBuffer fatal error (%s): %s\n", to_string(code),
                 message && *message ? message : "(no message)");
    std::fflush(stderr);
    std::abort();
}
template <class E>
[[noreturn]] void fatal_from(const E& e) noexcept {
    fatal(error_code_of(e), e.what());
}
} // namespace detail

namespace detail {
// Fail-soft region (proxies and pin scopes without exceptions): while one
// is open on this thread, a failed arena allocation records its code here
// and returns null instead of calling the fatal handler; the container
// operation then returns without effect.
struct SoftFailState {
    int depth = 0;
    XErrc code = XErrc::ok;
    // The last failure's sentence (null: its code's), and the region's depth.
    const char* text = nullptr;
    int text_depth = 0;
#if XBUFFER_NO_EXCEPTIONS
    // The last growth's preflight: its container, and the capacity to take
    // instead of the doubled one, which passes the maximum (0: the doubled).
    // The growth that follows reads and clears it; one that did not follow (a
    // key was there already) leaves it for the next preflight to overwrite.
    const void* refit_for = nullptr;
    std::uint32_t refit = 0;
#endif
};
inline SoftFailState& soft_fail_state() noexcept {
    static thread_local SoftFailState state;
    return state;
}
// True (and `code` recorded, with `text`, a literal) inside a fail-soft
// region.
XBUFFER_DETAIL_COLD inline bool soft_fail(XErrc code, const char* text = nullptr) noexcept {
    auto& state = soft_fail_state();
    if (state.depth == 0) return false;
    if (state.code == XErrc::ok) {
        state.code = code;
        state.text = text;
        state.text_depth = state.depth;
    }
    return true;
}
inline bool soft_fail_active() noexcept { return soft_fail_state().depth != 0; }
inline bool soft_fail_failed() noexcept {
    const auto& state = soft_fail_state();
    return state.depth != 0 && state.code != XErrc::ok;
}
class SoftFailScope {
public:
    SoftFailScope() noexcept : saved_(soft_fail_state().code) {
        auto& state = soft_fail_state();
        ++state.depth;
        state.code = XErrc::ok;
    }
    // The region's failure is its owner's to handle (failed(), code());
    // the enclosing region keeps its own.
    ~SoftFailScope() {
        auto& state = soft_fail_state();
        --state.depth;
        state.code = saved_;
    }
    SoftFailScope(const SoftFailScope&) = delete;
    SoftFailScope& operator=(const SoftFailScope&) = delete;
    bool failed() const noexcept { return soft_fail_state().code != XErrc::ok; }
    XErrc code() const noexcept { return soft_fail_state().code; }

private:
    XErrc saved_;
};
// The sentence of the failed region that closed just now (null: its code's;
// also when a region inside it failed later).
XBUFFER_DETAIL_COLD inline const char* closed_soft_fail_text() noexcept {
    const auto& state = soft_fail_state();
    return state.text_depth == state.depth + 1 ? state.text : nullptr;
}
} // namespace detail

// expected-style result of a try_* entry: a value or an XError. Union storage
// avoids constructing XError::message (std::string) on the success path
// (XReceiver::view on MSVC). Value constructors take references so a heavy value
// like XUntypedBuffer is moved once; forced destructor inlining only for
// trivially destructible T (XView).
namespace detail {
struct xresult_value_tag {};
struct xresult_emplace_tag {};
struct xresult_error_tag {};

template <class T, bool TrivialDtor = std::is_trivially_destructible_v<T>>
struct XResultStorage {
    union {
        T value_;
        XError error_;
    };
    bool has_value_;

    XBUFFER_DETAIL_INLINE explicit XResultStorage(xresult_emplace_tag) noexcept(std::is_nothrow_default_constructible_v<T>)
        : has_value_(true) {
        ::new (static_cast<void*>(&value_)) T();
    }
    XResultStorage(xresult_value_tag, T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : has_value_(true) {
        ::new (static_cast<void*>(&value_)) T(std::move(value));
    }
    template <class U = T, std::enable_if_t<std::is_same_v<U, T> && std::is_copy_constructible_v<U>, int> = 0>
    XResultStorage(xresult_value_tag, const U& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : has_value_(true) {
        ::new (static_cast<void*>(&value_)) T(value);
    }
    XBUFFER_DETAIL_COLD XResultStorage(xresult_error_tag, XError&& error) noexcept : has_value_(false) {
        ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD XResultStorage(xresult_error_tag, const XError& error) : has_value_(false) {
        ::new (static_cast<void*>(&error_)) XError(error);
    }
    XResultStorage(XResultStorage&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
        : has_value_(other.has_value_) {
        if (!has_value_) XBUFFER_DETAIL_UNLIKELY {
            construct_error_move(std::move(other.error_));
        } else {
            ::new (static_cast<void*>(&value_)) T(std::move(other.value_));
        }
    }
    XResultStorage(const XResultStorage&) = delete;
    XResultStorage& operator=(const XResultStorage&) = delete;

    XResultStorage& operator=(XResultStorage&& other) noexcept(std::is_nothrow_move_constructible_v<T>) {
        if (this == &other) return *this;
        destroy();
        has_value_ = other.has_value_;
        if (!has_value_) XBUFFER_DETAIL_UNLIKELY {
            construct_error_move(std::move(other.error_));
        } else {
            ::new (static_cast<void*>(&value_)) T(std::move(other.value_));
        }
        return *this;
    }

    XBUFFER_DETAIL_COLD void construct_error_move(XError&& error) noexcept {
        ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD void fail_emplace(XError&& error) noexcept {
        value_.~T();
        has_value_ = false;
        ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD void destroy_error() noexcept { error_.~XError(); }

    void destroy() noexcept {
        if (!has_value_) XBUFFER_DETAIL_UNLIKELY {
            destroy_error();
        } else {
            value_.~T();
        }
    }

    ~XResultStorage() noexcept { destroy(); }
};

template <class T>
struct XResultStorage<T, true> {
    union {
        T value_;
        XError error_;
    };
    bool has_value_;

    XBUFFER_DETAIL_INLINE explicit XResultStorage(xresult_emplace_tag) noexcept(std::is_nothrow_default_constructible_v<T>)
        : has_value_(true) {
        ::new (static_cast<void*>(&value_)) T();
    }
    XBUFFER_DETAIL_INLINE XResultStorage(xresult_value_tag, T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : has_value_(true) {
        ::new (static_cast<void*>(&value_)) T(std::move(value));
    }
    template <class U = T, std::enable_if_t<std::is_same_v<U, T> && std::is_copy_constructible_v<U>, int> = 0>
    XBUFFER_DETAIL_INLINE XResultStorage(xresult_value_tag, const U& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : has_value_(true) {
        ::new (static_cast<void*>(&value_)) T(value);
    }
    XBUFFER_DETAIL_COLD XResultStorage(xresult_error_tag, XError&& error) noexcept : has_value_(false) {
        ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD XResultStorage(xresult_error_tag, const XError& error) : has_value_(false) {
        ::new (static_cast<void*>(&error_)) XError(error);
    }
    XBUFFER_DETAIL_INLINE XResultStorage(XResultStorage&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
        : has_value_(other.has_value_) {
        if (!has_value_) XBUFFER_DETAIL_UNLIKELY {
            construct_error_move(std::move(other.error_));
        } else {
            ::new (static_cast<void*>(&value_)) T(std::move(other.value_));
        }
    }
    XResultStorage(const XResultStorage&) = delete;
    XResultStorage& operator=(const XResultStorage&) = delete;

    XResultStorage& operator=(XResultStorage&& other) noexcept(std::is_nothrow_move_constructible_v<T>) {
        if (this == &other) return *this;
        destroy();
        has_value_ = other.has_value_;
        if (!has_value_) XBUFFER_DETAIL_UNLIKELY {
            construct_error_move(std::move(other.error_));
        } else {
            ::new (static_cast<void*>(&value_)) T(std::move(other.value_));
        }
        return *this;
    }

    XBUFFER_DETAIL_COLD void construct_error_move(XError&& error) noexcept {
        ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD void fail_emplace(XError&& error) noexcept {
        value_.~T();
        has_value_ = false;
        ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD void destroy_error() noexcept { error_.~XError(); }

    XBUFFER_DETAIL_INLINE void destroy() noexcept {
        if (!has_value_) XBUFFER_DETAIL_UNLIKELY destroy_error();
    }

    XBUFFER_DETAIL_INLINE ~XResultStorage() noexcept { destroy(); }
};

template <class T, bool Copyable = std::is_copy_constructible_v<T>>
struct XResultCopyStorage : XResultStorage<T> {
    using XResultStorage<T>::XResultStorage;
    XResultCopyStorage(const XResultCopyStorage&) = delete;
    XResultCopyStorage& operator=(const XResultCopyStorage&) = delete;
    XResultCopyStorage(XResultCopyStorage&&) = default;
    XResultCopyStorage& operator=(XResultCopyStorage&&) = default;
};

template <class T>
struct XResultCopyStorage<T, true> : XResultStorage<T> {
    using XResultStorage<T>::XResultStorage;
    XResultCopyStorage(const XResultCopyStorage& other)
        : XResultStorage<T>(other.has_value_ ? XResultStorage<T>(xresult_value_tag{}, other.value_)
                                             : XResultStorage<T>(xresult_error_tag{}, other.error_)) {}
    XResultCopyStorage(XResultCopyStorage&&) = default;
    XResultCopyStorage& operator=(const XResultCopyStorage& other) {
        if (this == &other) return *this;
        XResultCopyStorage tmp(other);
        XResultStorage<T>::operator=(std::move(tmp));
        return *this;
    }
    XResultCopyStorage& operator=(XResultCopyStorage&&) = default;
};
} // namespace detail

namespace detail {
// The error an XResult with a value reports.
XBUFFER_DETAIL_COLD inline const XError& empty_error() noexcept {
    static const XError empty{};
    return empty;
}
} // namespace detail

template <class T>
class XResult;

namespace detail {
template <class T, class Step>
XBUFFER_DETAIL_INLINE XResult<T> try_v_emplace(Step&& step);
} // namespace detail

template <class T>
class XResult : private detail::XResultCopyStorage<T> {
    using Base = detail::XResultCopyStorage<T>;
public:
    XBUFFER_DETAIL_INLINE XResult(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : Base(detail::xresult_value_tag{}, std::move(value)) {}
    template <class U = T, std::enable_if_t<std::is_same_v<U, T> && std::is_copy_constructible_v<U>, int> = 0>
    XBUFFER_DETAIL_INLINE XResult(const U& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : Base(detail::xresult_value_tag{}, value) {}
    XBUFFER_DETAIL_COLD XResult(XError&& error) noexcept
        : Base(detail::xresult_error_tag{}, std::move(error)) {}
    XBUFFER_DETAIL_COLD XResult(const XError& error)
        : Base(detail::xresult_error_tag{}, error) {}

    XBUFFER_DETAIL_INLINE explicit XResult(detail::xresult_emplace_tag tag) noexcept(std::is_nothrow_default_constructible_v<T>)
        : Base(tag) {}

    XBUFFER_DETAIL_INLINE bool has_value() const noexcept { return this->has_value_; }
    XBUFFER_DETAIL_INLINE explicit operator bool() const noexcept { return this->has_value_; }
    T& value() & { require_value(); return this->value_; }
    const T& value() const& { require_value(); return this->value_; }
    T&& value() && { require_value(); return std::move(this->value_); }
    // Unchecked access, like std::optional and std::expected: only with a
    // value. Builds without NDEBUG (and XBUFFER_HARDENED=1 builds) check it
    // and fail as value() does.
    XBUFFER_DETAIL_INLINE T& operator*() & noexcept { debug_require(); return this->value_; }
    XBUFFER_DETAIL_INLINE const T& operator*() const& noexcept { debug_require(); return this->value_; }
    XBUFFER_DETAIL_INLINE T&& operator*() && noexcept { debug_require(); return std::move(this->value_); }
    XBUFFER_DETAIL_INLINE T* operator->() noexcept { debug_require(); return &this->value_; }
    XBUFFER_DETAIL_INLINE const T* operator->() const noexcept { debug_require(); return &this->value_; }
    // The error; an empty XError (code ok, no message) when there is a value.
    const XError& error() const& noexcept { return this->has_value_ ? detail::empty_error() : this->error_; }
    XError error() && noexcept { return this->has_value_ ? XError{} : std::move(this->error_); }
    XErrc code() const noexcept { return this->has_value_ ? XErrc::ok : this->error_.code; }

private:
    template <class U, class Step>
    friend XResult<U> detail::try_v_emplace(Step&& step);
    XBUFFER_DETAIL_COLD void fail_emplace(XError&& error) noexcept { Base::fail_emplace(std::move(error)); }

    XBUFFER_DETAIL_COLD void fail_require() const {
#if XBUFFER_NO_EXCEPTIONS
        detail::fatal(this->error_.code, this->error_.message.c_str());
#else
        throw XException(this->error_.code, this->error_.message);
#endif
    }
    XBUFFER_DETAIL_INLINE void require_value() const {
        if (!this->has_value_) XBUFFER_DETAIL_UNLIKELY fail_require();
    }
    XBUFFER_DETAIL_INLINE void debug_require() const noexcept {
#if !defined(NDEBUG) || XBUFFER_HARDENED
        if (!this->has_value_) XBUFFER_DETAIL_UNLIKELY detail::fatal(this->error_.code,
            ("XResult: operator* or -> without a value: " + this->error_.message).c_str());
#endif
    }
};

template <>
class XResult<void> {
public:
    XBUFFER_DETAIL_INLINE XResult() noexcept : has_error_(false) {}
    XBUFFER_DETAIL_COLD XResult(XError error) noexcept : has_error_(error.code != XErrc::ok) {
        if (has_error_) ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD XResult(const XResult& other) : has_error_(other.has_error_) {
        if (has_error_) ::new (static_cast<void*>(&error_)) XError(other.error_);
    }
    XBUFFER_DETAIL_INLINE XResult(XResult&& other) noexcept : has_error_(other.has_error_) {
        if (has_error_) XBUFFER_DETAIL_UNLIKELY construct_error_move(std::move(other.error_));
    }
    XBUFFER_DETAIL_COLD XResult& operator=(const XResult& other) {
        if (this == &other) return *this;
        XResult tmp(other);
        *this = std::move(tmp);
        return *this;
    }
    XBUFFER_DETAIL_INLINE XResult& operator=(XResult&& other) noexcept {
        if (this == &other) return *this;
        if (has_error_) XBUFFER_DETAIL_UNLIKELY destroy_error();
        has_error_ = other.has_error_;
        if (has_error_) XBUFFER_DETAIL_UNLIKELY construct_error_move(std::move(other.error_));
        return *this;
    }
    XBUFFER_DETAIL_INLINE ~XResult() noexcept {
        if (has_error_) XBUFFER_DETAIL_UNLIKELY destroy_error();
    }

    XBUFFER_DETAIL_INLINE bool has_value() const noexcept { return !has_error_; }
    XBUFFER_DETAIL_INLINE explicit operator bool() const noexcept { return !has_error_; }
    const XError& error() const& noexcept { return has_error_ ? error_ : detail::empty_error(); }
    // The error; an empty XError (code ok, no message) when there is none.
    XError error() && noexcept { return has_error_ ? std::move(error_) : XError{}; }
    XBUFFER_DETAIL_INLINE XErrc code() const noexcept { return has_error_ ? error_.code : XErrc::ok; }

private:
    XBUFFER_DETAIL_COLD void construct_error_move(XError&& error) noexcept {
        ::new (static_cast<void*>(&error_)) XError(std::move(error));
    }
    XBUFFER_DETAIL_COLD void destroy_error() noexcept { error_.~XError(); }

    union {
        char ok_;
        XError error_;
    };
    bool has_error_;
};
using XStatus = XResult<void>;

namespace detail {
// Receive-path status. With exceptions every failure throws and a function
// returning vstatus returns void (the code is what it was without this
// type). Without them it returns false after recording the failure in
// pending_error(), and XBUFFER_VTRY passes a false up.
#if XBUFFER_NO_EXCEPTIONS
struct [[nodiscard]] vstatus {
    bool ok;
    constexpr vstatus(bool value) noexcept : ok(value) {}
    constexpr explicit operator bool() const noexcept { return ok; }
};
constexpr vstatus vok() noexcept { return true; }
#else
using vstatus = void;
constexpr void vok() noexcept {}
#endif

// The first failure of the current receive call (no-exceptions builds).
// Function-local: for a namespace-scope inline thread_local with a destructor
// MinGW GCC emits a strong TLS init symbol per TU, so two TUs fail to link.
inline XError& pending_error() noexcept {
    static thread_local XError error;
    return error;
}

[[noreturn]] inline void unreachable_rethrow() noexcept { std::abort(); }

#if defined(__GNUC__) || defined(__clang__)
[[gnu::cold, gnu::noinline]]
#endif
inline bool record_failure(XErrc code, std::string message) {
    pending_error().code = code;
    pending_error().message = std::move(message);
    return false;
}

[[noreturn]] inline void fatal_pending() noexcept {
    fatal(pending_error().code, pending_error().message.c_str());
}

// A failure that is returned: `code` and the text, without the text when
// there is no memory for it.
XBUFFER_DETAIL_COLD inline XError failure(XErrc code, const char* text, const char* more = "") {
    XError out{code, {}};
#if XBUFFER_NO_EXCEPTIONS
    out.message.append(text).append(more);
#else
    try { out.message.append(text).append(more); } catch (const std::bad_alloc&) {}
#endif
    return out;
}

#if !XBUFFER_NO_EXCEPTIONS
// Inside a catch block: the error a try_* entry reports for the exception
// in flight. Exceptions that are not std::exception propagate.
XBUFFER_DETAIL_COLD inline XError current_exception_error() {
    const auto error = [](XErrc code, const char* text) { return failure(code, text); };
    try {
        throw;
    } catch (const XException& e) {
        return error(e.code(), e.what());
    } catch (const std::bad_alloc& e) {
        return error(XErrc::host_allocation_failed, e.what());
    } catch (const std::invalid_argument& e) {
        return error(XErrc::invalid_argument, e.what());
    } catch (const std::length_error& e) {
        return error(XErrc::length_error, e.what());
    } catch (const std::exception& e) {
        return error(XErrc::unspecified, e.what());
    }
}
#endif

// The pending failure, moved out (no-exceptions builds).
XBUFFER_DETAIL_COLD inline XError take_pending_error() noexcept {
    XError error = std::move(pending_error());
    pending_error().code = XErrc::ok;
    pending_error().message.clear();
    return error;
}

// A failure of the receive path starts with the name of the function that
// checks ("reload_verified<T>(): bad magic"). Here it takes the name of the
// one the user called, `entry`; a text without such a start stays as it is.
XBUFFER_DETAIL_COLD inline XError entered_as(const char* entry, XError error) noexcept {
    const std::size_t at = error.message.find(">(): ");
    if (at == std::string::npos) return error;
#if XBUFFER_NO_EXCEPTIONS
    error.message.replace(0, at + 3, entry);
#else
    try { error.message.replace(0, at + 3, entry); } catch (const std::bad_alloc&) {}
#endif
    return error;
}
// What a try_* entry reports, under the name of `entry`.
XBUFFER_DETAIL_COLD inline XError failure_of(const char* entry) {
#if XBUFFER_NO_EXCEPTIONS
    return entered_as(entry, take_pending_error());
#else
    return entered_as(entry, current_exception_error());
#endif
}

// A try_* entry around a receive-path call `step` (returning vstatus): its
// failure comes back as an XError instead of an exception or a fatal error.
// `entry`: see entered_as (null: the step's function is the one called).
template <class Step>
XBUFFER_DETAIL_INLINE XStatus try_v(Step&& step, const char* entry = nullptr) {
#if XBUFFER_NO_EXCEPTIONS
    if (!step()) XBUFFER_DETAIL_UNLIKELY
        return entry ? failure_of(entry) : take_pending_error();
    return {};
#else
    try {
        step();
        return {};
    } catch (...) {
        return entry ? failure_of(entry) : current_exception_error();
    }
#endif
}

// try_v for a call that fills `out`: `out` itself on success.
template <class T, class Step>
XBUFFER_DETAIL_INLINE XResult<T> try_v_into(T& out, Step&& step) {
    XStatus status = try_v(step);
    if (!status) XBUFFER_DETAIL_UNLIKELY return std::move(status).error();
    return XResult<T>(std::move(out));
}

// Constructs T directly inside the returned XResult<T> (NRVO, no move_from)
// and fills it with `step(value)`. On failure destroys T and stores the error.
template <class T, class Step>
XBUFFER_DETAIL_INLINE XResult<T> try_v_emplace(Step&& step) {
    XResult<T> out(xresult_emplace_tag{});
#if XBUFFER_NO_EXCEPTIONS
    if (!step(*out)) XBUFFER_DETAIL_UNLIKELY out.fail_emplace(take_pending_error());
#else
    try {
        step(*out);
    } catch (...) {
        out.fail_emplace(current_exception_error());
    }
#endif
    return out;
}

struct IgnoreFailure {
    void operator()(XErrc, const char*) const noexcept {}
};
// Runs f in a fail-soft region (a pin scope): the code of a failed arena
// allocation, or ok. With exceptions, an XException or std::bad_alloc that f
// lets out is caught and turned into its code; others propagate. A failure
// goes to fail(code, text) after the region (text null: the code's sentence).
template <class F, class Fail = IgnoreFailure>
XBUFFER_DETAIL_INLINE XErrc run_fail_soft(F&& f, Fail&& fail = {}) {
#if XBUFFER_NO_EXCEPTIONS
    XErrc code;
    {
        SoftFailScope soft;
        f();
        code = soft.code();
    }
    if (code != XErrc::ok) XBUFFER_DETAIL_UNLIKELY fail(code, closed_soft_fail_text());
    return code;
#else
    try {
        f();
        return XErrc::ok;
    } catch (const XException& e) {
        const XErrc code = e.code() == XErrc::unspecified ? XErrc::out_of_storage : e.code();
        fail(code, e.what());
        return code;
    } catch (const std::bad_alloc&) {
        fail(XErrc::host_allocation_failed, nullptr);
        return XErrc::host_allocation_failed;
    }
#endif
}
} // namespace detail


#if XBUFFER_NO_EXCEPTIONS
// A failure outside the receive path: there is nobody to return it to.
#  define XBUFFER_THROW(...) ::xbuffer::detail::fatal_from(__VA_ARGS__)
#  define XBUFFER_TRY if (true)
#  define XBUFFER_CATCH(...) else if (false)
#  define XBUFFER_RETHROW ::xbuffer::detail::unreachable_rethrow()
// Receive path: record and return false.
#  define XBUFFER_VFAIL(Exception, code, ...) \
    return ::xbuffer::detail::record_failure((code), (__VA_ARGS__))
#  define XBUFFER_VFAIL_STD(Exception, code, ...) \
    return ::xbuffer::detail::record_failure((code), (__VA_ARGS__))
#  define XBUFFER_VFAIL_BAD_ALLOC() \
    return ::xbuffer::detail::record_failure( \
        ::xbuffer::XErrc::host_allocation_failed, std::bad_alloc().what())
#  define XBUFFER_VTRY(...) \
    do { if (!(__VA_ARGS__)) XBUFFER_DETAIL_UNLIKELY return false; } while (0)
// XBUFFER_VTRY in a function that returns `failed` instead of a vstatus.
#  define XBUFFER_VTRY_OR(failed, ...) \
    do { if (!(__VA_ARGS__)) XBUFFER_DETAIL_UNLIKELY return failed; } while (0)
// A receive-path call from code that cannot return the failure.
#  define XBUFFER_VREQUIRE(...) \
    do { if (!(__VA_ARGS__)) ::xbuffer::detail::fatal_pending(); } while (0)
#  define XBUFFER_VNORETURN
// A receive-path block whose failure runs `undo` before it propagates. With
// exceptions it is try { ... } catch (...) { undo; throw; }; without them
// the block is a lambda whose false runs undo and returns false. The block
// must not return from the enclosing function.
#  define XBUFFER_ROLLBACK_BEGIN \
    if (!([&]() -> ::xbuffer::detail::vstatus {
#  define XBUFFER_ROLLBACK_END(...) \
        return ::xbuffer::detail::vok(); }())) { __VA_ARGS__; return false; }
#else
#  define XBUFFER_THROW(...) throw __VA_ARGS__
#  define XBUFFER_TRY try
#  define XBUFFER_CATCH(...) catch (__VA_ARGS__)
#  define XBUFFER_RETHROW throw
// Exception is an XBuffer exception type taking (code, message).
#  define XBUFFER_VFAIL(Exception, code, ...) throw Exception((code), (__VA_ARGS__))
// A standard exception type taking only the message.
#  define XBUFFER_VFAIL_STD(Exception, code, ...) throw Exception(__VA_ARGS__)
#  define XBUFFER_VFAIL_BAD_ALLOC() throw std::bad_alloc()
#  define XBUFFER_VTRY(...) (__VA_ARGS__)
#  define XBUFFER_VTRY_OR(failed, ...) (__VA_ARGS__)
#  define XBUFFER_VREQUIRE(...) (__VA_ARGS__)
#  define XBUFFER_VNORETURN [[noreturn]]
#  define XBUFFER_ROLLBACK_BEGIN try {
#  define XBUFFER_ROLLBACK_END(...) } catch (...) { __VA_ARGS__; throw; }
#endif

namespace detail {
// The cold throw of a request past maximum_capacity or the payload limit (a
// container, string or block that cannot exist in any payload, or growth
// past the maximum): XBadAlloc with capacity_exceeded, as proxies and the
// preflight report it; out_of_storage is for storage the policy or OS
// cannot provide.
[[noreturn]] XBUFFER_DETAIL_COLD inline void throw_capacity_exceeded() {
    XBUFFER_THROW(XBadAlloc(XErrc::capacity_exceeded, capacity_failure_message));
}
} // namespace detail

} // namespace xbuffer
