#ifndef XBUFFER_CORE_H
#define XBUFFER_CORE_H

// The C interface of the native library under the C# version (csharp/README.md):
// one library for every message type. Type tables built by the generated C#
// code say what it needs to know of a type. Internal to the C# package, whose
// Runtime/XTypeTable.cs and Runtime/XControl.cs hold the same layouts.

#include <stdint.h>

#if defined(XBUFFER_CORE_STATIC)
#  define XC_API
#elif defined(_WIN32)
#  if defined(XBUFFER_CORE_BUILD)
#    define XC_API __declspec(dllexport)
#  else
#    define XC_API __declspec(dllimport)
#  endif
#else
#  define XC_API __attribute__((visibility("default")))
#endif

// On 32-bit Windows the convention of the Windows API: the .NET 11.0 JIT can
// lose the result of a cdecl call (dotnet/runtime issue 137798). The other
// platforms have only one.
#if defined(_WIN32)
#  define XC_CALL __stdcall
#else
#  define XC_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Raised with every change of what C# and this library share.
#define XC_INTERFACE 3u

typedef enum XKind { XK_Plain, XK_Char, XK_Bool, XK_String, XK_Vector, XK_Set, XK_Map, XK_Record } XKind;
typedef enum XScalar {
    XS_None, XS_I8, XS_U8, XS_I16, XS_U16, XS_I32, XS_U32, XS_I64, XS_U64, XS_F32, XS_F64, XS_Text, XS_Optional
} XScalar;

// A type. Tables are never freed.
typedef struct XType {
    int32_t kind;              // XKind
    int32_t size, align;       // sizeof and alignof of the C++ type
    int32_t order;             // XScalar: of a key type, and of the keys of a set or map; XS_Optional: a Record
                               // that is an XOptional, whose byte 0 says whether it has a value
    int32_t check;             // 1: some byte patterns are invalid
    int32_t fieldCount;        // Record: the members a full check visits
    int32_t headCount;         // container heads inside one value, nested records flattened
    const struct XType* elem;  // Vector, Set: the element; Map: the entry, a Record that starts with the key
    const int32_t* fieldAt;
    const struct XType* const* fieldType;
    const int32_t* headAt;     // in declaration order
    const struct XType* const* headType;
} XType;

// One buffer, as C# sees it. Offsets count from `image`. The memory of a freed
// buffer is kept for the next one, so a view that outlives its buffer finds a
// newer version.
typedef struct XCtl {
    uint8_t* image;    // may move in every call that takes the buffer
    uint32_t version;  // one more whenever elements that a view may name have moved
    uint32_t rootEnd;  // offsets below lie in the root object, which never moves; 0: no root
    uint32_t error;    // the XErrc of the last failed call
    void* core;        // null: disposed
    struct XCtl* next;
} XCtl;

// The sender's side of one receiver's delta stream (XDeltaBaseline).
typedef struct XBase XBase;

#define XC_FAILED 0xFFFFFFFFu   // the call failed: see XCtl.error
#define XC_REMOVED 0xFFFFFFFEu  // xc_follow, xc_follow_run: the element is gone

// XC_INTERFACE in the upper half, then the library's version as 0xMMmmpp.
XC_API uint64_t XC_CALL xc_abi(void);

// ---- buffers ---------------------------------------------------------------
// A buffer without a root; null when the host has no memory.
XC_API XCtl* XC_CALL xc_new(const XType* root, uint64_t schemaHash, uint64_t rootTypeId, uint32_t maximumCapacity);
XC_API void XC_CALL xc_free(XCtl* c);

// These return an XErrc, 0 for ok. `full`: the full check, else the header is
// checked and a maximum that the sender outgrew is raised (a trusted link). A
// refused message leaves no root.
XC_API uint32_t XC_CALL xc_reset(XCtl* c);  // an empty root
XC_API uint32_t XC_CALL xc_load(XCtl* c, const void* wire, uint32_t bytes, int32_t full);
// Receiving in place: room for `bytes` in the buffer (null: failed), and the message there.
XC_API void* XC_CALL xc_prepare(XCtl* c, uint32_t bytes, int32_t full);
XC_API uint32_t XC_CALL xc_commit(XCtl* c, uint32_t bytes, int32_t full);
XC_API uint32_t XC_CALL xc_apply(XCtl* c, const void* delta, uint32_t bytes);  // from a server: never the full check
// What the deltas applied since the last xc_clear_changes changed; everything
// before the first one, after a key delta, and where it is not known better.
// Of `count` elements of `stride` bytes from offset `first` on: the first one
// from index `from` on that has another value or is new, with all it owns, and
// in `*end` the next one after it that has not. `count`: there is none.
XC_API uint32_t XC_CALL xc_changed(XCtl* c, uint32_t first, uint32_t stride, uint32_t count, uint32_t from, uint32_t* end);
XC_API void XC_CALL xc_clear_changes(XCtl* c);
XC_API uint32_t XC_CALL xc_verify(XCtl* c);    // the full check of the content as it is
XC_API uint32_t XC_CALL xc_relayout(XCtl* c);  // the content dense, without free blocks
XC_API uint32_t XC_CALL xc_shrink(XCtl* c);    // storage past the content given back

// What to send, valid until the buffer changes: the image itself when it is
// the wire. Null: failed.
XC_API const void* XC_CALL xc_wire(XCtl* c, uint32_t* bytes);
XC_API XBase* XC_CALL xc_base_new(void);
XC_API void XC_CALL xc_base_free(XBase* b);
// The change since the last delta of `b`, the whole content the first time;
// `digest`: with a digest that the receiver checks. Valid until the next call
// with `b`. Null: failed.
XC_API const void* XC_CALL xc_save_delta(XCtl* c, XBase* b, int32_t digest, uint32_t* bytes);

// ---- content ---------------------------------------------------------------
// `head`: the offset of a container's head; `type`: the container. Offsets and
// indexes are the caller's to check. XC_FAILED: failed, nothing changed.

// Where what lay at `offset` at `version` lies now; XC_REMOVED, or XC_FAILED
// when the content was replaced, the buffer freed, or, for an element, more
// moved since than is kept (at least the last 32,768 blocks).
XC_API uint32_t XC_CALL xc_follow(XCtl* c, uint32_t offset, uint32_t version);
// The same for elements side by side, `*bytes` of them from `offset` on: where
// the first one lies, and in `*bytes` how much still lies side by side there.
XC_API uint32_t XC_CALL xc_follow_run(XCtl* c, uint32_t offset, uint32_t version, uint32_t* bytes);
// One more element, every byte 0, before element `index`: its offset.
XC_API uint32_t XC_CALL xc_open(XCtl* c, const XType* type, uint32_t head, uint32_t index);
// The same for a set or map with string keys: the element starts with `key`.
XC_API uint32_t XC_CALL xc_open_text(XCtl* c, const XType* type, uint32_t head, uint32_t index, const void* key,
                                     uint32_t length);
XC_API uint32_t XC_CALL xc_remove(XCtl* c, const XType* type, uint32_t head, uint32_t index);
XC_API uint32_t XC_CALL xc_reserve(XCtl* c, const XType* type, uint32_t head, uint32_t capacity);
// A vector of plain elements takes `count` elements from `source`, which may lie in the buffer.
XC_API uint32_t XC_CALL xc_assign(XCtl* c, const XType* type, uint32_t head, const void* source, uint32_t count);
XC_API uint32_t XC_CALL xc_clear(XCtl* c, const XType* type, uint32_t head);
// Every container in the value at `offset` ends, its bytes become 0.
XC_API uint32_t XC_CALL xc_destroy(XCtl* c, const XType* type, uint32_t offset);
XC_API uint32_t XC_CALL xc_set_text(XCtl* c, uint32_t head, const void* text, uint32_t length);

#ifdef __cplusplus
}
#endif

#endif
