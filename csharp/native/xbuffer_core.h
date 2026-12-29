#ifndef XBUFFER_CORE_H
#define XBUFFER_CORE_H

// The C interface of the native library under the C# version (csharp/README.md): one library for every message type, which
// the generated C# code describes when the program starts. Internal to the C# package, whose Native.cs and XControl.cs hold
// the same functions and layouts. What a call does is what the C++ call that it names does; docs/API.md.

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

// On 32-bit Windows the convention of the Windows API: the .NET 11.0 JIT can lose the result of a cdecl call (dotnet/runtime
// issue 137798). The other platforms have only one.
#if defined(_WIN32)
#  define XC_CALL __stdcall
#else
#  define XC_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Raised with every change of what C# and this library share.
#define XC_INTERFACE 6u

// A type, and a message with its name. Both stay for the rest of the process.
typedef struct XType XType;
typedef struct XMessage XMessage;

typedef struct XField {
    const char* name;
    uint32_t name_length;
    uint32_t offset;
    const XType* type;
} XField;

// Copied by xc_type(), except the types that it names.
typedef struct XDescription {
    uint32_t kind;          // xbuffer::image::Kind
    uint32_t size, align;   // sizeof and alignof of the C++ type
    uint32_t count;         // array: its elements; record: its fields
    const XType* element;   // vector, optional, array; map: the key
    const XType* value;     // map
    const XField* fields;   // record: in the order of their offsets, with XSpare
    const XType* before;    // record: the version of it that came before, or null
    const void* start;      // record: the bytes of T{}, or null if they are all zero
} XDescription;

// How the entries of a map lie.
typedef struct XEntry {
    uint32_t size;
    uint32_t value;         // the offset of the value
    uint32_t signpost;      // the size of a signpost; 0: this map never has any
} XEntry;

// One buffer, as C# sees it. The memory of a freed one is kept for the next, so a view that outlives its buffer finds another
// version.
typedef struct XCtl {
    uint8_t* root;          // the root object; it moves only when no edit is open
    uint32_t version;       // another one after each call that changes the buffer, and when an edit opens or ends
    uint32_t writing;       // the version while an edit is open, else 0
    uint32_t checks;        // 1: notes which places a change ends, and changes the version then
    uint32_t error;         // the XErrc of the last call that returned null
    // An edit that only writes values needs no call. If `quiet` is 1, C# begins one alone, with untold = 1. The next call tells
    // the core and clears `untold`; if that happens before the end of the edit, it ends with xc_end().
    uint32_t quiet;
    uint32_t untold;
    uint32_t sendable;      // the size of the image if xc_borrow() would find it 32 bytes in front of the root, else 0
    uint32_t ask;           // 1: call xc_look() first, C++ is at work in the buffer. Or it is gone, and `core` is null
    void* core;             // null: disposed
    // For this library alone.
    void* buffer;           // the xbuffer::image::Buffer
    void* shared;           // the xbuffer::image::Shared of a buffer that belongs to the C++ program, else null
    struct XCtl* next;
    uint32_t shares;        // how many attached to a shared one
} XCtl;

// XC_INTERFACE in the upper half, then the version of the library as 0xMMmmpp.
XC_API uint64_t XC_CALL xc_abi(void);

XC_API const XType* XC_CALL xc_type(const XDescription* description);
XC_API void XC_CALL xc_entry(const XType* map, XEntry* entry);
// `*fingerprint` tells whether C# and C++ mean the same.
XC_API const XMessage* XC_CALL xc_message(const char* name, uint32_t length, const XType* root, uint32_t to_players,
                                          uint64_t* fingerprint);

// ---- buffers ---------------------------------------------------------------
// Those that return an uint32_t return an XErrc, 0 for ok.

// Null without memory.
XC_API XCtl* XC_CALL xc_new(const XMessage* message, uint32_t limit, uint32_t checks);
// The buffer of an xbuffer::XShared<T>, by its handle. The same XCtl for all that attach to one, each with an xc_free().
// Null: `*error` says why, `refused` for a program with another version or other settings of the library.
XC_API XCtl* XC_CALL xc_attach(const XMessage* message, void* handle, uint32_t checks, uint32_t* error);
XC_API void XC_CALL xc_look(XCtl* c);
XC_API void XC_CALL xc_free(XCtl* c);

// For an edit that begins while `quiet` is 0; the second also for one that `untold` does not tell of any more.
XC_API uint32_t XC_CALL xc_begin(XCtl* c);
XC_API uint32_t XC_CALL xc_end(XCtl* c);

// Valid until the buffer changes, the second until the next call of it as well. Null: see XCtl.error.
XC_API const void* XC_CALL xc_borrow(XCtl* c, uint32_t* bytes);
XC_API const void* XC_CALL xc_pack(XCtl* c, uint32_t* bytes);
// `*bytes`: the size of `out`, then of the message.
XC_API uint32_t XC_CALL xc_pack_into(XCtl* c, void* out, uint32_t* bytes);

// `care`: xbuffer::image::Care.
XC_API uint32_t XC_CALL xc_load(XCtl* c, const void* message, uint32_t bytes, uint32_t care, uint32_t limit);
// The buffer lends its memory to a message that is still arriving, and is empty.
XC_API uint32_t XC_CALL xc_prepare(XCtl* c, uint32_t bytes, uint32_t limit, void** memory);
XC_API uint32_t XC_CALL xc_commit(XCtl* from, XCtl* to, uint32_t bytes, uint32_t care);

XC_API uint32_t XC_CALL xc_clear(XCtl* c);
XC_API uint32_t XC_CALL xc_reserve(XCtl* c, uint32_t bytes);
XC_API uint32_t XC_CALL xc_copy(XCtl* to, XCtl* from);
XC_API void XC_CALL xc_set_limit(XCtl* c, uint32_t limit);
XC_API uint32_t XC_CALL xc_size(XCtl* c);
XC_API uint64_t XC_CALL xc_memory(XCtl* c);

// Deltas for one buffer and audience: xbuffer::XDeltaSender, with memory for the last frame, which stays until the next call.
typedef struct XSender XSender;
typedef struct XFrame {
    const void* start;
    uint32_t bytes;
    uint8_t whole, empty;   // of XDeltaFrame
} XFrame;
XC_API XSender* XC_CALL xc_new_sender(void);   // null: no memory
XC_API void XC_CALL xc_free_sender(XSender* sender);
XC_API uint32_t XC_CALL xc_next(XSender* sender, XCtl* c, XFrame* frame);
XC_API uint32_t XC_CALL xc_whole(XSender* sender, XFrame* frame);
XC_API void XC_CALL xc_restart(XSender* sender);
// What xbuffer::XDeltaReceiver holds. Starts as zeros.
typedef struct XStream {
    uint64_t id, change;
    uint32_t next;
} XStream;
XC_API uint32_t XC_CALL xc_apply(XCtl* c, XStream* stream, const void* frame, uint32_t bytes, uint32_t limit);

// What the messages of this program say when a connection opens. As xc_pack_into().
XC_API uint32_t XC_CALL xc_hello(const XMessage* const* messages, uint32_t count, void* out, uint32_t* bytes);
// different[i] becomes 1 if the two ends cannot exchange messages[i], else 0.
XC_API uint32_t XC_CALL xc_check_hello(const XMessage* const* messages, uint32_t count, const void* hello, uint32_t bytes,
                                       uint8_t* different);

// ---- content, while an edit is open -----------------------------------------
// `head` is a container of this type. Indexes are the caller's to check.

// A new element, T{}: its place.
XC_API void* XC_CALL xc_add(XCtl* c, const XType* list, void* head);
XC_API void* XC_CALL xc_insert(XCtl* c, const XType* list, void* head, uint32_t index);
XC_API void XC_CALL xc_erase(XCtl* c, const XType* list, void* head, uint32_t index, uint32_t count);
// Those of which the bit in `gone` is set, that of element i in gone[i / 64].
XC_API void XC_CALL xc_erase_marked(XCtl* c, const XType* list, void* head, const uint64_t* gone);
XC_API void XC_CALL xc_resize(XCtl* c, const XType* list, void* head, uint32_t count);
// Elements without containers, which can lie in this list.
XC_API void XC_CALL xc_append(XCtl* c, const XType* list, void* head, const void* from, uint32_t count);
XC_API void XC_CALL xc_assign(XCtl* c, const XType* list, void* head, const void* from, uint32_t count);

// The place of the new entry, whose key belongs at this index: a number of the size of the key type, or a text.
XC_API void* XC_CALL xc_insert_entry(XCtl* c, const XType* map, void* head, uint32_t index, const void* key, uint32_t length);
XC_API void XC_CALL xc_erase_entry(XCtl* c, const XType* map, void* head, uint32_t index);

XC_API void XC_CALL xc_reserve_elements(XCtl* c, const XType* container, void* head, uint32_t count);
XC_API void XC_CALL xc_clear_elements(XCtl* c, const XType* container, void* head);

XC_API void XC_CALL xc_set_text(XCtl* c, void* head, const void* text, uint32_t length);
XC_API void XC_CALL xc_clear_text(XCtl* c, void* head);
XC_API void XC_CALL xc_append_text(XCtl* c, void* head, const void* text, uint32_t length);

XC_API void* XC_CALL xc_emplace(XCtl* c, const XType* optional, void* place);
XC_API void XC_CALL xc_reset(XCtl* c, const XType* optional, void* place);

// *to = *from, which can lie in another buffer.
XC_API void XC_CALL xc_copy_value(XCtl* c, const XType* type, void* to, const void* from);
// What C# has written into values: bool becomes 0 or 1, and what belongs to no value of an XOptional 0.
XC_API void XC_CALL xc_clean(const XType* type, void* values, uint32_t count);

// 1: a change since this version has ended the place. 2: the version is from before the edit. For buffers with `checks`.
XC_API uint32_t XC_CALL xc_ended(XCtl* c, const void* place, uint32_t version);

#ifdef __cplusplus
}
#endif

#endif
