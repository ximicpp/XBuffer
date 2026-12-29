// The memory of one message, and the two ways to it: XSpace, and XConstSpace for reading. The first part of the memory is the
// control block that C++, C# and Python share.
#pragma once

#include <xbuffer/config.hpp>
#include <xbuffer/format.hpp>
#include <xbuffer/layout.hpp>
#include <xbuffer/memory.hpp>
#include <xbuffer/type.hpp>

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>

namespace xbuffer {

class XSpace;
class XStringAccess;
template <class T>
class XVectorAccess;
template <class K, class V>
class XMapAccess;
template <class K, class V>
class XMapView;
template <class T>
class XOptionalAccess;
template <class T>
class XView;

namespace image {

// ---------------------------------------------------------------- the control block

// Types that no field of a record has, see Own.
enum class Offset : std::uint32_t {};   // in the message, or a number of bytes
enum class Units : std::uint32_t {};    // bytes / 8
enum class Stamp : std::uint32_t {};
enum class Chains : std::uint64_t {};
enum class Change : std::uint64_t {};
enum class Enter : std::uint32_t {};    // a reason to come in first, see enter() below

// The memory of a message is one piece, until it is full. Then another piece continues the offsets, so that no block moves and
// no reference ends while a program changes the message; borrow() puts all of it into one again. An offset is looked for in the
// first piece and then in the last one, which between them hold nearly everything that a program touches.
//
// A message that is only read has these 32 bytes too, with one piece: XView.
struct Windows {
    std::byte* first;      // the first piece: byte 0 of the message
    std::byte* last;       // the last piece, or null while there is only one
    Offset first_bytes;    // of the first piece
    Offset last_from;      // the offset at which the last piece begins, and its bytes. Both 0 while there is only one
    Offset last_bytes;
    Units room_first;      // first_bytes / 8, or 0 while somebody watches: a push compares with this one
};

struct Watcher;
struct Ledger;
struct Piece;

// What there is to a buffer besides its type. C# and Python read the fields up to `version`, at these places. The rest is only for
// this library, in C++ and below C#, which changes the same messages with the same code: so all of it is the same with every
// compiler and every setting of a build, and `version` stands for the whole.
struct Space {
    Windows windows;
    Units room_last;               // last_bytes / 8, or 0 while somebody watches
    Stamp stamp;                   // what a view of C# compares with its own at each access: `current`, or 0 while somebody
                                   // watches. No view has the stamp 0, so each access then goes its slow way
    Stamp current;                 // the stamp of the views that are valid. Another one whenever all references end
    Enter enter;                   // 0, or why somebody who wants to change something has to come in first. Threads that only
                                   // read may all store 0 here: enter_of() and set_enter()
    std::uint64_t version;         // SHARED_VERSION

    Own end;                       // of the message so far: a new block goes here
    Own room;                      // where the memory ends. 0: there is none, and `first` leads to the constant T{}
    Own dead;                      // the bytes in blocks that are known to be no longer in use
    Own lowest;                    // the end comes back only to here: blocks in front of it die where they are
    Own limit;
    Own careful;                   // 0, or what is not as usual when a block is taken or given back: IS_HELD and the others below
    Own drops_seen;                // `*drops` when what is in use was counted the last time
    Own counted;                   // how much that was. Or how much arrived, or was there after tidying
    Chains chains;                 // which chains of dead blocks are not empty
    // First what the first change after borrow() and the next borrow() need: with many messages, all of this is out of the cache.
    const std::atomic<std::uint32_t>* drops;   // `dropped` of the C++ side, or null
    Watcher* watchers;             // the one that came last
    Piece* pieces;                 // all but the first one, the last one first
    Change change;                 // for who sends deltas, see change_of() in ext/changes.hpp
    const Table* table;            // of the root
    Change base;                   // for who receives deltas, see base_of() there. Both are 0 when the content is new
    const MemoryFunctions* memory;
    Ledger* ledger;                // of a debug build, or null
    void* owned;                   // the memory of the first piece, as it was taken
    static constexpr std::uint32_t CHAIN_COUNT = 40;
    Own heads[CHAIN_COUNT];        // the first block of each chain
};
static_assert(std::is_standard_layout_v<Space> && std::is_trivially_copyable_v<Space>);
static_assert(offsetof(Windows, first) == 0 && offsetof(Windows, last) == sizeof(void*));
static_assert(offsetof(Windows, first_bytes) == 2 * sizeof(void*) && offsetof(Windows, last_from) == 2 * sizeof(void*) + 4);
static_assert(offsetof(Windows, last_bytes) == 2 * sizeof(void*) + 8 && offsetof(Windows, room_first) == 2 * sizeof(void*) + 12);
static_assert(offsetof(Space, windows) == 0 && offsetof(Space, room_last) == 2 * sizeof(void*) + 16);
static_assert(offsetof(Space, stamp) == 2 * sizeof(void*) + 20 && offsetof(Space, current) == 2 * sizeof(void*) + 24);
static_assert(offsetof(Space, enter) == 2 * sizeof(void*) + 28 && offsetof(Space, version) == 2 * sizeof(void*) + 32);

// Space::careful
inline constexpr std::uint32_t IS_HELD = 1;    // inside a transaction, see hold() in ext/changes.hpp
inline constexpr std::uint32_t IS_TOLD = 2;    // there is a watcher or a ledger, which hears of every block
inline constexpr std::uint32_t IS_CLEAN = 4;   // a message for players: blocks that are not in use are 0
inline constexpr std::uint32_t FOLLOWS = 8;    // the content came with apply() of a delta. Then nothing lays it out anew, for the
                                               // next frame changes the bytes where the sender has them
inline constexpr std::uint32_t IS_SHARED = 16; // C++ of several libraries changes it, see expect_drops()
// Nobody has to hear of a block, and the chains can be used.
XBUFFER_INLINE bool is_usual(const Space& space) noexcept { return (space.careful & (IS_HELD | IS_TOLD)) == 0; }
XBUFFER_INLINE bool is_clean(const Space& space) noexcept { return (space.careful & IS_CLEAN) != 0; }

// Two libraries can change one message only if they have this number in common. The lowest byte is raised with every change of
// Space, of SharedSpace in ext/share.hpp, of a class that they point to, or of the bytes of a message. With AddressSanitizer the
// number is another one: code without it does not know that dead blocks are poisoned.
inline constexpr std::uint64_t SHARED_VERSION = 4 | std::uint64_t{sizeof(Space)} << 8 | std::uint64_t{XBUFFER_POISON} << 32;

// ---------------------------------------------------------------- where things are

// All of these end the program if the place lies outside of the message: the handle belongs to another one.
//
// In a piece between the first and the last one. Pure: whoever asks for the size of a text only does not look for its place.
XBUFFER_PURE std::byte* place_between(const Windows& windows, std::uint32_t offset) noexcept;
// The lowest three bits of the offset do not count: in a handle they say something else. With IN_WINDOWS a place in between is
// null: a function that leaves this case to another one, which it calls at its end, needs no stack frame. IS_EXACT: they say
// that the block is exact, which saves an instruction.
template <bool IN_WINDOWS = false, bool IS_EXACT = false>
XBUFFER_INLINE std::byte* at(const Windows& windows, std::uint32_t offset) noexcept {
    constexpr auto WITHOUT_BITS = [](std::uint32_t place) { return IS_EXACT ? place - EXACT : place & ~(BLOCK_ALIGN - 1); };
    if (offset < static_cast<std::uint32_t>(windows.first_bytes)) [[likely]] {
        return windows.first + WITHOUT_BITS(offset);
    }
    const std::uint32_t there = offset - static_cast<std::uint32_t>(windows.last_from);
    if (there < static_cast<std::uint32_t>(windows.last_bytes)) [[likely]] {
        return windows.last + WITHOUT_BITS(there);
    }
    return IN_WINDOWS ? nullptr : place_between(windows, offset);
}
// What a handle leads to if it is not a text in the handle itself. Of an empty container any place, without a content.
XBUFFER_INLINE std::byte* content_of(const Windows& windows, const Handle& handle) noexcept {
    return at(windows, handle.at);
}
XBUFFER_INLINE std::string_view text_of(const Windows& windows, const Handle& text) noexcept {
    if (text.in_place()) {
#if defined(__GNUC__) && !defined(__clang__)
        __asm__("");
#endif
        return {reinterpret_cast<const char*>(&text) + 1, text.length_in_place()};
    }
    return {reinterpret_cast<const char*>(content_of(windows, text)), text.size};
}
// The text of a key. It is in the handle or in an exact block, for nobody changes it.
XBUFFER_INLINE std::string_view text_of_key(const Windows& windows, const Handle& key) noexcept {
    if ((key.at & EXACT) == 0) [[unlikely]] {
        return {reinterpret_cast<const char*>(&key) + 1, key.length_in_place()};
    }
    return {reinterpret_cast<const char*>(at<false, true>(windows, key.at)), key.size};
}
XBUFFER_INLINE Room& room_at(std::byte* content) noexcept { return object_at<Room>(content)[-1]; }
XBUFFER_INLINE const Room& room_at(const std::byte* content) noexcept { return object_at<Room>(content)[-1]; }

// The content of a list or a map that has room for one more, else null. One comparison finds out that the block has room and
// lies in the first piece: see Handle. An empty list says 0, and the Room in front of the message has a capacity of 0.
XBUFFER_INLINE std::byte* content_with_room(const Space& space, const Handle& handle) noexcept {
    const std::uint32_t size = handle.size;   // before all else: then a loop can keep it in a register
    std::byte* content;
    if (std::rotr(std::uint32_t{handle.at}, 3) < static_cast<std::uint32_t>(space.windows.room_first)) [[likely]] {
        content = space.windows.first + handle.at;
    } else {
        const std::uint32_t there = handle.at - static_cast<std::uint32_t>(space.windows.last_from);
        if (std::rotr(there, 3) >= static_cast<std::uint32_t>(space.room_last)) [[unlikely]] {
            return nullptr;
        }
        content = space.windows.last + there;
    }
    return size < room_at(content).capacity ? content : nullptr;
}

// ---------------------------------------------------------------- blocks

// A dead block waits in the chain of its size. Its first 8 bytes lead to the next one. One chain for each size up to 256 bytes,
// then one for the sizes up to four times as large, and so on.
struct Dead {
    std::uint32_t next;   // 0: there is none
    std::uint32_t bytes;
};
inline constexpr std::uint32_t MAX_SMALL_BLOCK = 256;

std::uint32_t take_slowly(Space& space, std::uint32_t bytes);
void give_slowly(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept;

XBUFFER_INLINE void take_from_chain(Space& space, std::uint32_t chain, std::uint32_t bytes, std::uint32_t next) noexcept {
    space.heads[chain] = next;
    space.chains = static_cast<Chains>(static_cast<std::uint64_t>(space.chains) & ~(std::uint64_t{next == 0} << chain));
    space.dead -= bytes;
}
// A block of this many bytes, a multiple of 8: its offset. From the chain of its size, or from the end; adds a piece if need be.
// In a message for players it is all zeros, unless the caller says that it is going to write all of it. Every caller writes the
// first 8 bytes: they have been a Dead, or become a Room.
enum class Fill : bool { some, all };
// Zeros for a new block at the end, and up to 24 bytes behind it, where there is nothing yet.
XBUFFER_INLINE void clear_new(std::byte* place, std::size_t bytes) noexcept {
    static_assert(COPY_SLACK >= 32);
    if (bytes > 128) [[unlikely]] {
        std::memset(place, 0, bytes);
        return;
    }
    struct Zeros {
        std::uint64_t a = 0, b = 0;
    };
    const auto clear_32 = [](std::byte* at) {   // not memset: GCC can make a `rep stos` of it, which takes 10 ns
        store(at, Zeros{});
        store(at + 16, Zeros{});
    };
    clear_32(place);
    if (bytes > 32) {
        clear_32(place + bytes - 32);
        if (bytes > 64) {
            clear_32(place + 32);
            clear_32(place + bytes - 64);
        }
    }
}
struct NewBlock {
    std::uint32_t offset;
    std::byte* place;
};
// The same, or null if take_slowly() has to do it.
XBUFFER_INLINE NewBlock take_quickly(Space& space, std::uint64_t size, Fill fill = Fill::some) noexcept {
    if (!XBUFFER_POISON && is_usual(space) && size <= MAX_SMALL_BLOCK) [[likely]] {
        const std::uint32_t bytes = static_cast<std::uint32_t>(size);
        const std::uint32_t chain = bytes / BLOCK_ALIGN - 1;
        if ((static_cast<std::uint64_t>(space.chains) >> chain & 1) != 0) {
            const std::uint32_t found = space.heads[chain];
            std::byte* const place = at<true>(space.windows, found);
            if (place != nullptr) [[likely]] {
                take_from_chain(space, chain, bytes, load<Dead>(place).next);
            }
            return {found, place};
        }
        const std::uint32_t end = space.end;
        if (bytes <= space.room - end) [[likely]] {
            space.end = end + bytes;
            std::byte* const place = at<true>(space.windows, end);
            if (fill == Fill::some && is_clean(space)) {
                clear_new(place, bytes);
            }
            return {end, place};
        }
    }
    return {0, nullptr};
}
XBUFFER_INLINE NewBlock take(Space& space, std::uint32_t bytes, Fill fill = Fill::some) {
    const NewBlock block = take_quickly(space, bytes, fill);
    if (block.place != nullptr) [[likely]] {
        return block;
    }
    const std::uint32_t offset = take_slowly(space, bytes);
    return {offset, at(space.windows, offset)};
}
// A block that nobody uses any more, or the end of one.
XBUFFER_INLINE void give(Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept {
    if (XBUFFER_POISON || !is_usual(space) || bytes > MAX_SMALL_BLOCK) [[unlikely]] {
        return give_slowly(space, offset, bytes);
    }
    if (offset + bytes == space.end && offset >= space.lowest) {
        space.end = offset;   // what lies behind the end can be anything: whoever takes it clears it
        return;
    }
    std::byte* const block = at<true>(space.windows, offset);
    if (block == nullptr || is_clean(space)) [[unlikely]] {
        return give_slowly(space, offset, bytes);
    }
    space.dead += bytes;
    const std::uint32_t chain = bytes / BLOCK_ALIGN - 1;
    const std::uint64_t chains = static_cast<std::uint64_t>(space.chains);
    store(block, Dead{(chains >> chain & 1) != 0 ? std::uint32_t{space.heads[chain]} : 0, bytes});
    space.heads[chain] = offset;
    space.chains = static_cast<Chains>(chains | std::uint64_t{1} << chain);
}

// Views of C# and references of C++ have all ended: a new stamp. The first step of every call that says so.
void end_references(Space& space) noexcept;

// ---------------------------------------------------------------- coming in

// Every way to a root that is not constant begins here, and every reference that can change something begins at such a root. So
// this is the one place where a change can be noticed before it happens, and a plain `world->gold = 5` stays plain.
inline constexpr Enter FREE_TO_CHANGE{0};
// There is no memory yet, and `first` leads to the constant message T{}. Takes memory.
inline constexpr Enter EMPTY_BUFFER{1};
// Nobody has come in since borrow(), next() or apply(). Stores 0 and no more, so threads of C# that only read may all do it.
inline constexpr Enter UNTOUCHED{2};
// A transaction is open. Tells its watcher that every byte may change, because nobody sees what C++ writes after this.
inline constexpr Enter HELD{3};
// The message was given back by the language that it belongs to, and somebody still knows its address. Ends the program.
inline constexpr Enter GONE{4};

// As an atomic with relaxed order. A std::atomic_ref would do it too, but not every C++20 library has one.
XBUFFER_INLINE Enter enter_of(const Space& space) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    return static_cast<const volatile Enter&>(space.enter);
#else
    Enter result;
    __atomic_load(&space.enter, &result, __ATOMIC_RELAXED);
    return result;
#endif
}
XBUFFER_INLINE void set_enter(Space& space, Enter reason) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    static_cast<volatile Enter&>(space.enter) = reason;
#else
    __atomic_store(&space.enter, &reason, __ATOMIC_RELAXED);
#endif
}

void enter_slowly(Space& space);
XBUFFER_INLINE void enter(Space& space) {
    if (enter_of(space) != FREE_TO_CHANGE) [[unlikely]] {
        enter_slowly(space);
    }
}

// ---------------------------------------------------------------- records outside of their message

// `unit = Unit{}` leaves blocks that nobody uses and nobody has counted. The destructor of a container that still has a block
// notes it here, for all messages of the program. borrow(), next() and tidy() of a buffer that somebody has changed since then
// walk through the content once and count what is in use, but only one that has grown since the last time, is over its limit or
// is for players: else one dropped record would make every message of the program count.
inline constinit std::atomic<std::uint32_t> dropped{0};
XBUFFER_COLD void note_drop() noexcept { dropped.fetch_add(1, std::memory_order_relaxed); }
// Before this library changes a message. Each library can have a counter of its own, and a message knows only one. So one that
// several of them have changed is counted each time as if a record had been dropped.
XBUFFER_INLINE void expect_drops(Space& space) noexcept {
    if (space.drops != &dropped) [[unlikely]] {
        space.careful |= space.drops != nullptr ? IS_SHARED : 0;
        space.drops = &dropped;
    }
}
XBUFFER_INLINE std::uint32_t drops_so_far(const Space& space) noexcept {
    return (space.careful & IS_SHARED) != 0 ? space.drops_seen + 1
         : space.drops != nullptr           ? space.drops->load(std::memory_order_relaxed)
                                            : std::uint32_t{space.drops_seen};
}
XBUFFER_INLINE constexpr void let_go(const Handle& container) noexcept {
    if (container.in_block()) [[unlikely]] {
        note_drop();
    }
}

// ---------------------------------------------------------------- watching

// Somebody who has to see what happens to the content: a transaction, the checks of C#, those of a debug build. While there is
// one, `stamp`, `room_first` and `room_last` are 0. Then each access of a view and each push goes its slow way, in every
// language, and the slow way calls these functions and then does what it was asked for. What gives back or shortens a block, or
// writes a text into the block that it has, asks for `stamp` itself. What C++ writes into numbers calls nothing: see HELD.
//
// All of this is in every build: a release build of C++ can change a message that a debug build of C# watches.
struct Watches {
    // These bytes are about to change: a handle, a Room, elements that move, a text that is written over. Or a view of C# gives
    // out a reference to them, with which the program can change them. They can lie outside of the message, in a record that a
    // program has taken out: then there is nothing to do. When C++ comes in it can throw what the program's memory handler
    // throws, and nothing has changed then. After that everything has been told once.
    void (*writes)(Watcher& self, Space& space, std::byte* place, std::uint32_t bytes);
    // References to these bytes end: rule 2 in docs/DESIGN.md.
    void (*ends)(Watcher& self, Space& space, std::byte* place, std::uint32_t bytes) noexcept;
    void (*takes)(Watcher& self, Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept;
    // True: the watcher keeps the block for now. Nobody writes into it or takes it, and the watcher gives it back later itself.
    bool (*gives)(Watcher& self, Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept;
};
struct Watcher {
    const Watches* calls;
    Watcher* before = nullptr;
};
void watch(Space& space, Watcher& watcher) noexcept;
void stop_watching(Space& space, Watcher& watcher) noexcept;   // the one that came last

XBUFFER_COLD void tell_writes(Space& space, void* place, std::size_t bytes) {
    for (Watcher* watcher = space.watchers; watcher != nullptr; watcher = watcher->before) {
        watcher->calls->writes(*watcher, space, bytes_at(place), static_cast<std::uint32_t>(bytes));
    }
}
XBUFFER_COLD void tell_ends(Space& space, void* place, std::size_t bytes) noexcept {
    for (Watcher* watcher = space.watchers; watcher != nullptr; watcher = watcher->before) {
        watcher->calls->ends(*watcher, space, bytes_at(place), static_cast<std::uint32_t>(bytes));
    }
}
XBUFFER_INLINE void will_write(Space& space, void* place, std::size_t bytes) {
    if (space.watchers != nullptr) [[unlikely]] {
        tell_writes(space, place, bytes);
    }
}
XBUFFER_INLINE void will_end(Space& space, void* place, std::size_t bytes) noexcept {
    if (space.watchers != nullptr) [[unlikely]] {
        tell_ends(space, place, bytes);
    }
}

// What a debug build knows about the blocks of a message, to find the mistakes that docs/DESIGN.md names. Every build calls it, also
// a release build, so that both can work on one message. While there is one, nothing else is slower.
struct LedgerCalls {
    // A block that has another size now is taken again.
    void (*takes)(Ledger& self, const Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept;
    // True: the ledger keeps the block for a while, as a watcher does.
    bool (*gives)(Ledger& self, Space& space, std::uint32_t offset, std::uint32_t bytes) noexcept;
    // Somebody goes from a container to its content, or, with null, only names a field.
    void (*looks)(Ledger& self, const Space& space, const void* field, const Contents* contents) noexcept;
    // All references end: the first step of a call that says so.
    void (*settles)(Ledger& self, Space& space) noexcept;
    // The blocks have moved, or the buffer has another content. The next one who looks something up walks through it.
    void (*forgets)(Ledger& self) noexcept;
    // The message lies in other pieces now.
    void (*moves)(Ledger& self, const Space& space) noexcept;
    // Memory that the buffer does not need any more, which the ledger gives back later.
    void (*keeps)(Ledger& self, const MemoryFunctions& functions, void* memory, std::size_t bytes) noexcept;
    void (*ends)(Ledger& self) noexcept;   // with the buffer
};
struct Ledger {
    const LedgerCalls* calls;
};
void start_ledger(Space& space) noexcept;   // debug.hpp

// What the C++ interface calls in a debug build, and in others not at all.
XBUFFER_INLINE void start_checks([[maybe_unused]] Space& space) noexcept {
    if constexpr (XBUFFER_DEBUG != 0) {
        if (space.ledger == nullptr) {
            start_ledger(space);
        }
    }
}
XBUFFER_INLINE void look_at([[maybe_unused]] const Space* space, [[maybe_unused]] const void* field,
                            [[maybe_unused]] const Contents* contents = nullptr) noexcept {
    if constexpr (XBUFFER_DEBUG != 0) {
        if (space != nullptr && space->ledger != nullptr) {
            space->ledger->calls->looks(*space->ledger, *space, field, contents);
        }
    }
}

struct Inside;
struct HandleOf;

}  // namespace image

// ---------------------------------------------------------------- the interface

// A message that is only read, whatever it lies in: an XBuffer, an XSpace and an XView convert to it by themselves. A function
// that reads a part of any message takes this and the part: std::string_view name_of(XConstSpace in, const Unit& unit). It is two
// addresses and meant for arguments: it leads to that object, not to a copy.
class XConstSpace {
public:
    XConstSpace(const XSpace& space) noexcept;

    // The results are const so that `constant[name] = "Ada"` does not compile: it would change nothing but the result.
    const std::string_view operator[](const XString& text) const noexcept;
    template <class T>
    const std::span<const T> operator[](const XVector<T>& list) const noexcept;
    template <class K, class V>
    XMapView<K, V> operator[](const XMap<K, V>& map) const noexcept;

private:
    template <class>
    friend class XView;
    friend struct image::Inside;
    explicit XConstSpace(const image::Windows& view) noexcept : mWindows(&view) {}

    const image::Windows* mWindows;
    const image::Space* mSpace = nullptr;   // null for an XView. Only the checks of a debug build look at it
};

// The message that a record belongs to: the base class of every XBuffer. A function that changes a part of any message takes
// this and the part: void rename(XSpace& in, Unit& unit).
//
// in[field] is the way to everything that is not a number. For a field that can be changed it gives an access: two addresses, of
// the message and of the field, meant for one expression or one loop. For a constant field, and in a constant message, it gives
// the content itself: a std::string_view, a std::span or an XMapView.
class XSpace {
public:
    XSpace(const XSpace&) = delete;
    XSpace& operator=(const XSpace&) = delete;

    XStringAccess operator[](XString& text) noexcept;
    template <class T>
    XVectorAccess<T> operator[](XVector<T>& list) noexcept;
    template <class K, class V>
    XMapAccess<K, V> operator[](XMap<K, V>& map) noexcept;
    template <class T>
    XOptionalAccess<T> operator[](XOptional<T>& optional) noexcept;

    const std::string_view operator[](const XString& text) const noexcept { return XConstSpace(*this)[text]; }
    template <class T>
    const std::span<const T> operator[](const XVector<T>& list) const noexcept {
        return XConstSpace(*this)[list];
    }
    template <class K, class V>
    XMapView<K, V> operator[](const XMap<K, V>& map) const noexcept {
        return XConstSpace(*this)[map];
    }

    // Gives `to` the content of `from`: a record, or a field of any type. `from` belongs to `source`, which can be this message,
    // another buffer or a view, and can be a part of what `to` has now.
    template <class T>
    void copy(T& to, XConstSpace source, const T& from);

protected:
    XSpace(const image::Table& table, std::size_t limit) noexcept;
    XSpace(XSpace&& other) noexcept;              // `other` is empty then
    XSpace& operator=(XSpace&& other) noexcept;
    ~XSpace();

private:
    friend struct image::Inside;

    image::Space mSpace;
};

namespace image {

// The way from the interface to what is behind it, for the library and its extensions.
struct Inside {
    XBUFFER_INLINE static Space& of(XSpace& space) noexcept { return space.mSpace; }
    XBUFFER_INLINE static const Space& of(const XSpace& space) noexcept { return space.mSpace; }
    XBUFFER_INLINE static const Windows& windows_of(XConstSpace space) noexcept { return *space.mWindows; }
    XBUFFER_INLINE static const Space* space_of(XConstSpace space) noexcept { return space.mSpace; }
};
XBUFFER_INLINE Space& space_of(XSpace& space) noexcept { return Inside::of(space); }
XBUFFER_INLINE const Space& space_of(const XSpace& space) noexcept { return Inside::of(space); }

}  // namespace image

XBUFFER_INLINE XConstSpace::XConstSpace(const XSpace& space) noexcept
    : mWindows(&image::space_of(space).windows), mSpace(&image::space_of(space)) {}

}  // namespace xbuffer
