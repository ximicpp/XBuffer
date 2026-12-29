// XBuffer: one message that lies in memory the way it is sent.
//
//     XBuffer<World> world(256 << 10);                  // at most 256 KB
//     world->tick += 1;                                 // numbers are plain fields
//     Unit& unit = world[world->units].emplace_back();  // everything else goes through the buffer
//     world[unit.name] = "Archer";
//     world[world->stock][7] += 3;
//     send(world.borrow());                             // the memory itself, for our own servers
//     world.pack(message);                              // the compact form, for players and storage
//
// When a reference into a message ends:
// 1. All of them end with borrow(), tidy(), next(), load(), commit(), prepare(), apply(), clear(), copy_from(), reserve(), the
//    beginning and the end of a transaction, when the buffer is moved or swapped, and with it.
// 2. A reference to an element, and one to a value of a map, end with changes of their own list or map: see XVectorAccess and
//    XMapAccess.
// 3. Nothing else ends one. The memory of a message is not given back before a call of rule 1.
//
// One thread at a time changes a buffer. Any number of them may read a constant one, and pack() it.
//
// Inside transact() of the same buffer all calls of rule 1 that return a status return busy and change nothing. pack() does too.
// Moving or destroying the buffer there ends the program.
#pragma once

#include <xbuffer/config.hpp>
#if XBUFFER_DEBUG
#include <xbuffer/debug.hpp>
#endif
#include <xbuffer/layout.hpp>
#include <xbuffer/message.hpp>
#include <xbuffer/pack.hpp>
#include <xbuffer/space.hpp>
#include <xbuffer/status.hpp>
#include <xbuffer/type.hpp>
#include <xbuffer/values.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace xbuffer {

template <class T>
class XBuffer : public XSpace {
public:
    // Allocates nothing: the first change does. The limit counts when the message is sent; one above 2 GiB - 8 counts as
    // 2 GiB - 8. It moves along with the content.
    XBuffer() noexcept : XBuffer(image::MAX_USED) {}
    explicit XBuffer(std::size_t limit) noexcept : XSpace(image::MessageLayout<T>::TABLE, limit) {}
    XBuffer(XBuffer&& other) noexcept = default;
    XBuffer& operator=(XBuffer&& other) noexcept = default;

    // The message of another language in this process, such as XBuffer<World>.Address of C#, or one of an XShared. Null if it is
    // not a T, or if that side has another version of XBuffer. It belongs to the side that made it, and one thread at a time
    // changes it, whatever the language: xbuffer/ext/share.hpp.
    static XBuffer* from(void* address) noexcept {
        image::Space* const space = static_cast<image::Space*>(address);
        if (space == nullptr || space->version != image::SHARED_VERSION || image::enter_of(*space) == image::GONE ||
            space->table->fingerprint != fingerprint<T>()) {
            return nullptr;
        }
        image::expect_drops(*space);
        return reinterpret_cast<XBuffer*>(space);
    }

    // The root. An empty buffer that is not constant takes its memory now; what a constant one gave before is T{} and stays so.
    XBUFFER_INLINE T* operator->() { return &**this; }
    XBUFFER_INLINE T& operator*() {
        image::start_checks(image::space_of(*this));
        image::enter(image::space_of(*this));
        if constexpr (xbuffer::image::message_of<T>().to_players) {
            image::expect_drops(image::space_of(*this));   // what another library drops must not be seen either
        }
        return *image::object_at<T>(image::space_of(*this).windows.first + sizeof(image::Header));
    }
    XBUFFER_INLINE const T* operator->() const noexcept { return &**this; }
    XBUFFER_INLINE const T& operator*() const noexcept {
        return *image::object_at<T>(image::space_of(*this).windows.first + sizeof(image::Header));
    }

    // The image, without a copy: for the same machine, and for a peer that goes on changing the message. Only trusted peers
    // read this form. Valid until the next change. It tidies up if a quarter of the message is dead. It is not for a const
    // buffer: one thread borrows and hands the XWire to the others.
    // over_limit: the content is larger than the limit, however it is laid out. The bytes are there all the same.
    XWire borrow() noexcept { return image::borrow(image::space_of(*this)); }
    XWire borrow() const = delete;

    // What a message gives up is used again, but not all of it. borrow() and next() see to it that this does not become too
    // much. A program that only packs calls tidy() after each round of changes; if there is nothing to do, that is two
    // comparisons.
    XStatus tidy() noexcept { return image::tidy(image::space_of(*this), image::For::program); }

    // The compact form: the smallest, and the same bytes for the same content if its records have no padding. For players,
    // for storage and for most other machines. Never changes the buffer. The earlier content of `out` is replaced. With
    // over_limit the message is there all the same: an object that is too large to be sent can still be stored.
    XStatus pack(std::string& out) const;
    XStatus pack(std::vector<std::byte>& out) const;
    // Returns the part of `out` that was written. pack_room() bytes are enough in every state; with less the result can be
    // no_space, and size() is what to provide.
    XWire pack_into(std::span<std::byte> out) const noexcept;
    std::size_t pack_room() const noexcept { return size_bytes() + image::COPY_SLACK; }

    // The limit stays.
    XStatus copy_from(const XBuffer& other) noexcept {
        image::start_checks(image::space_of(*this));
        return image::copy_message(image::space_of(*this), image::space_of(other));
    }
    XStatus clear() noexcept { return image::clear(image::space_of(*this)); }   // the content is T{}; the memory stays
    // Room for a message of this size.
    XStatus reserve(std::size_t bytes) noexcept { return image::reserve(image::space_of(*this), bytes); }

    std::size_t limit() const noexcept { return image::space_of(*this).limit; }
    void set_limit(std::size_t limit) noexcept {
        image::space_of(*this).limit = static_cast<std::uint32_t>(limit < image::MAX_USED ? limit : image::MAX_USED);
    }
    std::size_t size_bytes() const noexcept { return image::space_of(*this).end; }      // of the message so far, with what is dead
    std::size_t memory_bytes() const noexcept { return image::space_of(*this).room; }   // room for a message of this size; 0 without memory
};

// ---------------------------------------------------------------- XSpace: what a buffer does without the type of its root

inline XSpace::XSpace(const image::Table& table, std::size_t limit) noexcept { image::set_up(mSpace, table, limit); }
inline XSpace::XSpace(XSpace&& other) noexcept {
    image::set_up(mSpace, *other.mSpace.table, 0);
    if (other.mSpace.ledger != nullptr) {
        image::start_checks(mSpace);
    }
    image::take_over(mSpace, other.mSpace);
}
inline XSpace& XSpace::operator=(XSpace&& other) noexcept {
    if (this != &other) {
        image::take_over(mSpace, other.mSpace);
    }
    return *this;
}
inline XSpace::~XSpace() { image::tear_down(mSpace); }

template <class T>
void XSpace::copy(T& to, XConstSpace source, const T& from) {
    image::look_at(&mSpace, &to);
    image::look_at(image::Inside::space_of(source), &from);
    if constexpr (image::IS_PLAIN<T>) {
        to = from;
    } else {
        image::copy(mSpace, image::bytes_at(&to), image::Inside::windows_of(source), image::bytes_at(&from), image::TABLE_OF<T>);
    }
}

template <class T>
XStatus XBuffer<T>::pack(std::string& out) const {
    return image::pack_to<image::MessageLayout<T>::TABLE>(image::space_of(*this), out);
}
template <class T>
XStatus XBuffer<T>::pack(std::vector<std::byte>& out) const {
    return image::pack_to<image::MessageLayout<T>::TABLE>(image::space_of(*this), out);
}
template <class T>
XWire XBuffer<T>::pack_into(std::span<std::byte> out) const noexcept {
    return image::pack_into<image::MessageLayout<T>::TABLE>(image::space_of(*this), out.data(), out.size());
}

}  // namespace xbuffer
