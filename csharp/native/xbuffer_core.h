#ifndef XBUFFER_CORE_H
#define XBUFFER_CORE_H

// The C interface of the native library below the C# version (csharp/README.md) and Python: one library for all message types,
// which the generated code describes when the program starts. What a call does is what the C++ call that it names does, see
// include/xbuffer.
//
// The caller reads and writes the message itself, see XCtl, and calls these functions for everything that takes or gives up
// memory. When references end is the same as in C++ (include/xbuffer/buffer.hpp); "rule 1" below is the one there, about calls
// that end all of them.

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

// Raised with every change of this file. The version on rewrite/core counts from 1.
#define XC_INTERFACE 66u

// XC_INTERFACE in the upper half, then the version of the library as 0xMMmmpp.
XC_API uint64_t XC_CALL xc_abi(void);

// ---- types -----------------------------------------------------------------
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
    uint32_t kind;          // the first column of docs/FINGERPRINT.md, xbuffer::image::Kind
    uint32_t size, align;   // sizeof and alignof of the C++ type
    uint32_t count;         // array: its elements; record: its fields
    const XType* element;   // vector, optional, array; map: the key
    const XType* value;     // map
    const XField* fields;   // record: in the order of their offsets, with XSpare
    const XType* before;    // record: the version of it that came before, or null
    const void* start;      // record: the bytes of T{}, or null if they are all zero
} XDescription;

XC_API const XType* XC_CALL xc_type(const XDescription* description);
// `*fingerprint` tells whether the caller and C++ mean the same.
XC_API const XMessage* XC_CALL xc_message(const char* name, uint32_t length, const XType* root, uint32_t to_players,
                                          uint64_t* fingerprint);
// How the block of a map lies, see docs/FORMAT.md: the bytes of a key and of a value, and whether the values stay.
typedef struct XShape {
    uint32_t key, value, stays;
} XShape;
XC_API void XC_CALL xc_shape(const XType* map, XShape* shape);

// ---- a buffer --------------------------------------------------------------
// The beginning of an XBuffer<T> in C++, which is the same object: nothing is kept twice. Its memory is never given back to the
// system. So a view that outlives its message finds another `stamp` here.
//
// An offset of the message is at first + offset if offset < first_bytes, else at last + (offset - last_from) if
// offset - last_from < last_bytes, else where xc_at() says. The root is at offset 32. The comparisons are right with the lowest
// three bits of a handle too, which are no part of the offset.
//
// A view is the address of this, that of a place in the message, and a number, which is `current` for a view of the root and is
// passed on to the views that are taken from a view. Before each access, compare the number with `stamp`. If they differ, call
// xc_look(), which is also how a transaction and the checks see what is done.
//
// To add to a list that has room, turn its place, or place - last_from, to the right by three bits and compare it with room_first
// or room_last. A list without room has a bit there that makes the number too large.
//
// To take the root, look at `enter`: 0 nothing to do; XC_EMPTY call xc_take_memory(); XC_UNTOUCHED store 0 there, which several
// threads can do at once; XC_HELD nothing, for what follows is seen; XC_GONE the message was given back.
typedef struct XCtl {
    uint8_t* first;
    uint8_t* last;          // null if there is only one piece of memory
    uint32_t first_bytes, last_from, last_bytes;
    uint32_t room_first, room_last;                 // first_bytes / 8, last_bytes / 8; 0 while somebody has to see each change
    uint32_t stamp;         // `current`, or 0 while somebody has to see each access
    uint32_t current;       // another one after each call of rule 1, never 0
    uint32_t enter;
    uint64_t version;       // of all that the languages share; compared by xc_attach()
} XCtl;
#define XC_EMPTY 1u
#define XC_UNTOUCHED 2u
#define XC_HELD 3u
#define XC_GONE 4u

// Functions that return a uint32_t without another word return an xbuffer::XErrc, 0 for ok. xc_attach() has one more:
#define XC_OTHER_LIBRARY 255u   // the two sides are different versions of XBuffer, or only one has AddressSanitizer

// Null: no memory.
XC_API XCtl* XC_CALL xc_new(const XMessage* message, uint32_t limit);
XC_API uint32_t XC_CALL xc_free(XCtl* c);   // busy: the message is inside its own transaction
// For the address that an XShared<T> of C++ or another xc_new() has given. The message stays with its owner; when that one gives
// it back, `enter` is XC_GONE. xc_detach() is needed then, too.
XC_API uint32_t XC_CALL xc_attach(void* address, const XMessage* message);
XC_API void XC_CALL xc_detach(XCtl* c);
// To find wrong use while a program is developed: xc_look() then sees each access, also for messages of C++. Each start needs a
// stop, before xc_free() or xc_detach().
XC_API uint32_t XC_CALL xc_start_checks(XCtl* c);
XC_API void XC_CALL xc_stop_checks(XCtl* c);

XC_API uint32_t XC_CALL xc_take_memory(XCtl* c);
XC_API void* XC_CALL xc_at(XCtl* c, uint32_t offset);

// Why xc_look() refuses.
#define XC_ENDED 1u         // rule 1
#define XC_ELEMENT_ENDED 2u // the element or value has gone, or its container has moved it. Only with checks
// The access of a view whose number is not `stamp`, to `bytes` bytes at `place`, which it may change. Returns the number that
// views taken from this one have, or 0: then the view has ended.
XC_API uint32_t XC_CALL xc_look(XCtl* c, const void* place, uint32_t bytes, uint32_t number, uint32_t* why);

// ---- the message as a whole ------------------------------------------------

// The result is `*start` and `*bytes`, valid until the next call of rule 1 or change. With over_limit they are there too.
XC_API uint32_t XC_CALL xc_borrow(XCtl* c, const void** start, uint32_t* bytes);
XC_API uint32_t XC_CALL xc_tidy(XCtl* c);
// `*bytes`: the size of `out`, then that of the message. xc_size() + 32 is always enough. With over_limit the message is there
// too. Several threads can pack one message.
XC_API uint32_t XC_CALL xc_pack_into(XCtl* c, void* out, uint32_t* bytes);

// `untrusted`: 1 looks at every byte and takes only what xc_pack_into() writes.
XC_API uint32_t XC_CALL xc_load(XCtl* c, const void* message, uint32_t bytes, uint32_t untrusted, uint32_t limit);
// Receives without a copy. `incoming` is a buffer that is there for this only: it takes the memory of `reuse`, which is empty
// then, and `bytes` bytes can be written to `*memory`. After xc_commit() they are the message of `to`. If that does not return
// ok, `to` is as before and the bytes stay where they are. `bytes` there: how many have come.
XC_API uint32_t XC_CALL xc_prepare(XCtl* incoming, XCtl* reuse, uint32_t bytes, uint32_t limit, void** memory);
XC_API uint32_t XC_CALL xc_commit(XCtl* incoming, XCtl* to, uint32_t bytes, uint32_t untrusted, uint32_t limit);

XC_API uint32_t XC_CALL xc_clear(XCtl* c);
XC_API uint32_t XC_CALL xc_reserve(XCtl* c, uint32_t bytes);
XC_API uint32_t XC_CALL xc_copy(XCtl* to, XCtl* from);
XC_API void XC_CALL xc_set_limit(XCtl* c, uint32_t limit);
XC_API uint32_t XC_CALL xc_size(XCtl* c);     // XBuffer::size_bytes()
XC_API uint32_t XC_CALL xc_memory(XCtl* c);   // XBuffer::memory_bytes()

// What the messages of this program say when a connection opens (xbuffer/ext/handshake.hpp). As xc_pack_into().
XC_API uint32_t XC_CALL xc_hello(const XMessage* const* messages, uint32_t count, void* out, uint32_t* bytes);
// different[i] becomes 1 if the two ends cannot exchange messages[i], else 0.
XC_API uint32_t XC_CALL xc_check_hello(const XMessage* const* messages, uint32_t count, const void* hello, uint32_t bytes,
                                       uint8_t* different);

// ---- transactions and deltas -----------------------------------------------

typedef struct XSender XSender;

// What xc_look() has saved in a transaction. A place at `first` + offset needs no other call if offset >= `bytes`, because it is
// new, or if the bit offset / 64 is set for all of its bytes.
typedef struct XSaved {
    const uint64_t* lines;  // null: always call it
    uint32_t bytes;
} XSaved;
// Everything that anybody changes in the message from now on is undone by xc_end_transaction() if `keep` is 0. Nothing has to be
// named: xc_look() saves what a view gives out. `memory`: XC_TRANSACTION bytes, which are in use and must not move until the end.
// `sender` is null or the one whose xc_next() sends this message: that compares then only what was given out or changed. If the
// result is not ok (busy, no_memory), there is no transaction and nothing to end. Both are calls of rule 1.
#define XC_TRANSACTION 1792u
XC_API uint32_t XC_CALL xc_begin_transaction(XCtl* c, XSender* sender, void* memory, XSaved* saved);
// refused, if `keep` is 0. With over_limit and no_memory everything is undone as well.
XC_API uint32_t XC_CALL xc_end_transaction(void* memory, uint32_t keep);

// Sends what has changed in a message since the last frame, to receivers that trust the sender. xbuffer/ext/delta.hpp
typedef struct XFrame {
    const uint8_t* start;   // valid until the next call for this sender
    uint32_t bytes;
    uint8_t whole;          // it starts from nothing
    uint8_t empty;          // it carries no change: sending it is optional
} XFrame;
XC_API XSender* XC_CALL xc_new_sender(void);   // null: no memory
XC_API uint32_t XC_CALL xc_free_sender(XSender* sender);   // busy: inside a transaction that was opened with it
// A call of rule 1. With over_limit the frame is there too, and it counts: send it, or call xc_restart(). With other results
// nothing is lost.
XC_API uint32_t XC_CALL xc_next(XSender* sender, XCtl* c, XFrame* frame);
// The content as of the last xc_next(), for a receiver that joins. need_whole: there was none, or none since xc_restart().
XC_API uint32_t XC_CALL xc_whole(XSender* sender, XFrame* frame);
XC_API void XC_CALL xc_restart(XSender* sender);   // the next frame is whole

// What the receiver of these frames remembers. All zeros in the beginning.
typedef struct XStream {
    uint64_t id, base, hash;
    uint32_t next, used;
} XStream;
// A call of rule 1. If the result is not ok, the message is as before. `checks`: 1 to end the program if the message was written to
// since the last frame, which only programs in development should pay for.
XC_API uint32_t XC_CALL xc_apply(XCtl* c, XStream* stream, const void* frame, uint32_t bytes, uint32_t limit, uint32_t checks);

// ---- content ---------------------------------------------------------------
// `handle` is a container of this type, at its place in the message. Indexes are the caller's to check. What an argument leads
// to can be a part of the container that changes.

// Lists. `from` has the bytes of the new elements, which have no containers, or is null for T{}. Returns the first new one.
XC_API void* XC_CALL xc_push(XCtl* c, const XType* list, void* handle, const void* from);
XC_API void* XC_CALL xc_insert(XCtl* c, const XType* list, void* handle, uint32_t index, uint32_t count, const void* from);
// Into a list of texts, which can be parts of this list.
XC_API void XC_CALL xc_insert_text(XCtl* c, void* handle, uint32_t index, const void* text, uint32_t length);
XC_API void XC_CALL xc_assign(XCtl* c, const XType* list, void* handle, const void* from, uint32_t count);
XC_API void XC_CALL xc_erase(XCtl* c, const XType* list, void* handle, uint32_t index, uint32_t count);
// Those of which the bit in `gone` is set, that of element i in gone[i / 64].
XC_API void XC_CALL xc_erase_marked(XCtl* c, const XType* list, void* handle, const uint64_t* gone);
XC_API void XC_CALL xc_resize(XCtl* c, const XType* list, void* handle, uint32_t count);

// Maps. A key is given as its bytes, a text without a zero. xc_find() returns the value, or null; `*index` is where the key is
// or where it belongs. xc_insert_entry() needs a key that is not there, and the index at which it belongs; the value is V{}.
XC_API void* XC_CALL xc_find(XCtl* c, const XType* map, const void* handle, const void* key, uint32_t length, uint32_t* index);
XC_API void* XC_CALL xc_value(XCtl* c, const XType* map, const void* handle, uint32_t index);
XC_API void* XC_CALL xc_insert_entry(XCtl* c, const XType* map, void* handle, uint32_t index, const void* key, uint32_t length);
XC_API void XC_CALL xc_erase_entry(XCtl* c, const XType* map, void* handle, uint32_t index);

// Lists, maps and texts. xc_clear_elements() keeps the block.
XC_API void XC_CALL xc_reserve_elements(XCtl* c, const XType* container, void* handle, uint32_t count);
XC_API void XC_CALL xc_clear_elements(XCtl* c, const XType* container, void* handle);

XC_API void XC_CALL xc_set_text(XCtl* c, void* handle, const void* text, uint32_t length);
XC_API void XC_CALL xc_append_text(XCtl* c, void* handle, const void* text, uint32_t length);

// XOptional. xc_emplace() returns the value, which is T{}.
XC_API void* XC_CALL xc_emplace(XCtl* c, const XType* optional, void* place);
XC_API void XC_CALL xc_reset(XCtl* c, const XType* optional, void* place);

// XSpace::copy(): *to = *from, for a value of any type. `from` lies in the message `source`, which can be `c` itself.
XC_API void XC_CALL xc_copy_value(XCtl* c, const XType* type, void* to, XCtl* source, const void* from);

#ifdef __cplusplus
}
#endif

#endif
