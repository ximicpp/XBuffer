// Message<T>: an object whose memory is its message.
//
//     off::Message<Hero> m;
//     m->level += 1;                                     // numbers as in any struct
//     m[m->name] = "Ada";                                // texts, lists and maps through the message they lie in
//     Item& sword = m[m->items][1001];
//     m[sword.name] = "Sword";
//     for (auto [id, item] : m[m->items]) ...
//     send(m.bytes());                                   // the memory itself, for our own servers
//     m.pack(out);                                       // the smallest form, for players and storage
//
// All references into a message end with bytes(), load(), prepare() and clear().
#pragma once

#include "walk.hpp"

#include <string>
#include <string_view>

namespace off {

// `trusted`: written by one of our own programs, and nobody could change it on the way. `anyone`: everything else; it has
// to be packed, and all of it is checked.
enum class From { our_servers, anyone };
enum class [[nodiscard]] Result { ok, not_a_message, wrong_type, damaged, too_large };

inline Result look_at_header(std::string_view message, u64 type, std::size_t least) {
    if (message.size() < sizeof(Header)) {
        return Result::not_a_message;
    }
    const Header h = load<Header>(message.data());
    if (h.mark != MARK) {
        return Result::not_a_message;
    }
    if (h.type != type) {
        return Result::wrong_type;
    }
    return h.used == message.size() && h.used >= least && h.used % 8 == 0 ? Result::ok : Result::damaged;
}

template <class Root>
class Message : public Space {
    static constexpr u32 ROOT_END = static_cast<u32>(round_up(sizeof(Header) + sizeof(Root)));

public:
    // `limit`: what a message may take at most, checked when it is sent and when one arrives.
    explicit Message(std::size_t limit = std::size_t{1} << 30) : Space(ROOT_END), mMost(limit) { start_empty(256); }
    Message(Message&& other) noexcept : Message(other.mMost) { swap(other); }
    Message& operator=(Message&& other) noexcept {
        swap(other);
        return *this;
    }

    OFF_INLINE Root& root() { return *reinterpret_cast<Root*>(mBase + sizeof(Header)); }
    OFF_INLINE const Root& root() const { return *reinterpret_cast<const Root*>(mBase + sizeof(Header)); }
    OFF_INLINE Root* operator->() { return &root(); }
    OFF_INLINE const Root* operator->() const { return &root(); }

    void clear() { start_empty(mRoom); }
    // Memory for a message of about this size. Only for an empty one.
    void reserve(std::size_t bytes) {
        if (bytes > mRoom) {
            start_empty(static_cast<u32>(bytes));
        }
    }

    // ------------------------------------------------ sending

    // The memory of the message, contiguous and with at most a quarter of free blocks. Empty if it is over the limit. Valid
    // until the message changes.
    std::string_view bytes() {
        settle();
        return mEnd > mMost ? std::string_view() : std::string_view(reinterpret_cast<const char*>(mBase), mEnd);
    }
    // The compact form. False if it is over the limit.
    bool pack(std::string& out) const {
        const std::size_t most = std::size_t{mEnd} + SLACK;
        if (out.size() < most) {
            out.resize(most);
        }
        out.resize(Walk::pack_message<Walk::Form::compact, Root>(*this, reinterpret_cast<Bytes>(out.data())));
        return out.size() <= mMost;
    }

    // ------------------------------------------------ receiving

    // An object from a copy of the message. One that is refused changes nothing.
    template <From FROM>
    Result load(std::string_view message) {
        const Result r = look<FROM>(message);
        if (r == Result::ok) {
            const u32 bytes = static_cast<u32>(message.size());
            if (bytes > mRoom || mLast != nullptr) [[unlikely]] {
                start(bytes);
            }
            open(mBase, mRoom);
            std::memcpy(mBase, message.data(), bytes);
            arrived(bytes);
        }
        return r;
    }
    // The network writes into the memory in which the message stays.
    std::span<char> prepare(std::size_t bytes) {
        start(static_cast<u32>(std::max<std::size_t>(std::min(bytes, mMost), ROOT_END)));
        std::memset(mBase, 0, ROOT_END);
        return {reinterpret_cast<char*>(mBase), std::min(bytes, mMost)};
    }
    template <From FROM>
    Result commit(std::size_t bytes) {
        const Result r = bytes > mRoom ? Result::damaged : look<FROM>({reinterpret_cast<const char*>(mBase), bytes});
        if (r == Result::ok) {
            arrived(static_cast<u32>(bytes));
        } else {
            clear();
        }
        return r;
    }
    template <From FROM>
    Result look(std::string_view message) const {
        Result r = look_at_header(message, FINGERPRINT<Root>, ROOT_END);
        if (r == Result::ok && message.size() > mMost) {
            r = Result::too_large;
        }
        if constexpr (FROM == From::anyone) {
            if (r == Result::ok &&
                !Walk::check_message<Root>(reinterpret_cast<const std::byte*>(message.data()), message.size())) {
                r = Result::damaged;
            }
        }
        return r;
    }

private:
    void start_empty(u32 room) {
        start(std::max(room, ROOT_END));
        std::memset(mBase, 0, ROOT_END);
        store(mBase, Header{MARK, ROOT_END, FINGERPRINT<Root>, 0, {}});
        new (mBase + sizeof(Header)) Root{};
    }
    OFF_INLINE void arrived(u32 bytes) {
        mEnd = bytes;
        mLowest = ROOT_END;
        mDead = reinterpret_cast<const Header*>(mBase)->dead;
        mChains = 0;
        if constexpr (OFF_DEBUG) {
            mLedger.clear();
            Walk::note(*this, std::as_const(root()));
        }
    }
    OFF_INLINE void settle() {
        if (mLast != nullptr) [[unlikely]] {
            join();
        }
        if (OFF_DEBUG || mDead > mEnd / 4 || (mDead >= 1024 && mDead >= mEnd / 8)) [[unlikely]] {
            tidy();
        }
        // Only what has changed: a copy of the message that follows at once would have to wait for the bytes just written.
        Header& h = *reinterpret_cast<Header*>(mBase);
        if (h.used != mEnd || h.dead != mDead) {
            h.used = mEnd;
            h.dead = mDead;
        }
    }
    OFF_NOINLINE void tidy() {
        const u32 live = mEnd - mDead;
        const u32 room = std::max(u32{mRoom}, static_cast<u32>(round_up(live + live / 4 + 256)));   // the growing form fits
        const Bytes owned = allocate_base(room);
        const u32 used = Walk::pack_message<Walk::Form::growing, Root>(*this, on_line(owned));
        if (used > room) {
            fail("the room for a message that is tidied up");
        }
        adopt(owned, used, room);
        mDead = 0;
        mChains = 0;
        if constexpr (OFF_DEBUG) {
            mLedger.clear();
            Walk::note(*this, std::as_const(root()));
        }
    }
    void swap(Message& other) noexcept {
        std::swap(mBase, other.mBase);
        std::swap(mLimit, other.mLimit);
        std::swap(mNear, other.mNear);
        std::swap(mLastBase, other.mLastBase);
        std::swap(mLastFrom, other.mLastFrom);
        std::swap(mLastRoom, other.mLastRoom);
        std::swap(mLastFrom8, other.mLastFrom8);
        std::swap(mLastRoom8, other.mLastRoom8);
        std::swap(mEnd, other.mEnd);
        std::swap(mRoom, other.mRoom);
        std::swap(mBaseRoom, other.mBaseRoom);
        std::swap(mDead, other.mDead);
        std::swap(mLowest, other.mLowest);
        std::swap(mChains, other.mChains);
        std::swap(mLast, other.mLast);
        std::swap(mOwned, other.mOwned);
        std::swap(mLedger, other.mLedger);
        std::swap(mFree, other.mFree);
        std::swap(mMost, other.mMost);
    }

    std::size_t mMost;
};

// A message read where it lies. Of a message from anyone, open() looks at the header alone, and every access looks whether the
// content lies in the message: what does not is empty. So nothing outside the message is ever read, and what nobody reads
// costs nothing. The content itself may be nonsense, such as keys in a wrong order; load() is there to refuse that.
template <class Root>
class View {
public:
    static constexpr std::size_t LEAST = round_up(sizeof(Header) + sizeof(Root));

    template <From FROM>
    static View open(std::string_view message) {   // which starts at a multiple of 8
        View v;
        v.mResult = look_at_header(message, FINGERPRINT<Root>, LEAST);
        if (reinterpret_cast<std::uintptr_t>(message.data()) % 8 != 0) {
            v.mResult = Result::damaged;
        }
        v.mBase = reinterpret_cast<const std::byte*>(message.data());
        v.mEnd = static_cast<u32>(message.size());
        v.mRoomy = FROM == From::our_servers;
        return v;
    }
    Result result() const { return mResult; }
    explicit operator bool() const { return mResult == Result::ok; }

    OFF_INLINE const Root& root() const { return *reinterpret_cast<const Root*>(mBase + sizeof(Header)); }
    OFF_INLINE const Root* operator->() const { return &root(); }
    OFF_INLINE std::string_view operator[](const Text& t) const {
        if (t.in_place()) {
            return {reinterpret_cast<const char*>(&t) + 1, (t.at & 0xff) >> 2 & 7};
        }
        const u32 at = t.block();
        const bool fine = at < mEnd && t.size <= mEnd - at;   // the first 8 bytes can always be read
        return {reinterpret_cast<const char*>(mBase + (fine ? at : 0)), fine ? u32{t.size} : 0};
    }
    template <class T>
    OFF_INLINE std::span<const T> operator[](const List<T>& list) const {
        const u32 at = list.block();
        const bool fine = at <= mEnd && u64{list.size} * sizeof(T) <= mEnd - at;
        return {reinterpret_cast<const T*>(mBase + (fine ? at : 0)), fine ? u32{list.size} : 0};
    }
    template <class K, class V>
    OFF_INLINE auto operator[](const Map<K, V>& map) const {
        // The free places of a map with room are only in messages of our own servers.
        const bool fine = map.roomy() ? mRoomy : map.block() <= mEnd && MAP_FORM<K, V>.bytes(map.size, false) <= mEnd - map.block();
        return Entries<K, const V, View>(*this, map, fine);
    }
    OFF_INLINE Bytes data(const Handle& h) const { return const_cast<Bytes>(mBase) + h.block(); }

private:
    const std::byte* mBase = nullptr;
    u32 mEnd = 0;
    bool mRoomy = false;
    Result mResult = Result::not_a_message;
};

}  // namespace off
