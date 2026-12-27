// transact(): a change that is kept whole or not at all. The function reads the content and names every place it writes;
// only these places are saved, so the cost does not depend on the size of the message.
// docs/rewrite/API.md, "Transactions".
#pragma once

#include <xbuffer/image.hpp>
#include <xbuffer/xbuffer.hpp>

#include <concepts>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace xbuffer {

class XWriter;

namespace image {

struct ChangedRanges;  // where the image may differ from the one before; XDeltaSender compares only these

// One transaction. What it saved and what it named belong to it, so transactions on different buffers can nest.
class Transaction {
public:
    explicit Transaction(Buffer& buffer) noexcept;
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction();  // not committed, also when the function throws: everything is put back

    const void* root() const noexcept;  // null: not opened, and commit() says why
    XStatus commit(ChangedRanges* changed = nullptr) noexcept;
    XStatus refuse() noexcept;

private:
    friend class xbuffer::XWriter;
    struct State;

    void* save(const void* value, std::size_t size, const Table* record);  // ends the program for another buffer's value

    Scope mScope;
    State* mState;
    XStatus mStatus;
};

}  // namespace image

// Hands out places to write. Each call saves what it hands out; a value of another buffer ends the program. References are
// valid until the function returns, except those into a container that grew.
class XWriter {
public:
    explicit XWriter(image::Transaction& transaction) noexcept : mTransaction(&transaction) {}
    XWriter(const XWriter&) = delete;
    XWriter& operator=(const XWriter&) = delete;

    template <class X>
    X& write(const X& value);  // the value and everything below it
    template <class X>
    void write(const X&&) = delete;  // a temporary is not in the buffer

    template <class X>
    X& append(const XVector<X>& vector);  // a new last element, X{}
    template <class X>
    X& insert(const XVector<X>& vector, const X* at);  // a new element X{} in front of `at`
    template <class X>
    void erase(const XVector<X>& vector, const X* at);
    template <class X, std::predicate<const X&> P>
    std::size_t erase_if(const XVector<X>& vector, P predicate) {
        const std::size_t before = vector.size();
        for (std::size_t i = 0; i != vector.size();) {
            if (predicate(vector[i])) {
                erase(vector, vector.begin() + i);
            } else {
                ++i;
            }
        }
        return before - vector.size();
    }
    // A position, not an index.
    template <class X>
    X& insert(const XVector<X>& vector, int at) = delete;
    template <class X>
    void erase(const XVector<X>& vector, int at) = delete;

    template <class K, class V>
    V& entry(const XMap<K, V>& map, typename XMap<K, V>::key_argument key);  // a new entry with V{} if there is none
    template <class K, class V>
    bool erase(const XMap<K, V>& map, typename XMap<K, V>::key_argument key);  // was there an entry?

private:
    image::Transaction* mTransaction;
};

namespace image {

template <class T, class F>
XStatus transact(XBuffer<T>& buffer, F&& f, ChangedRanges* changed) {
    static_assert(std::is_same_v<std::invoke_result_t<F, const T&, XWriter&>, bool>,
                  "transact(): the function returns bool, true to keep the changes");
    Transaction transaction(buffer_of(buffer));
    if (const void* const root = transaction.root()) {
        XWriter writer(transaction);
        if (!std::forward<F>(f)(*static_cast<const T*>(root), writer)) {
            return transaction.refuse();
        }
    }
    return transaction.commit(changed);
}

}  // namespace image

// Calls f(const T&, XWriter&). If the result is not ok, the image is byte for byte the one before: f returned false
// (refused), the content is over the limit and larger than before (over_limit), or there is no memory (no_memory).
template <class T, class F>
XStatus transact(XBuffer<T>& buffer, F&& f) {
    return image::transact(buffer, std::forward<F>(f), nullptr);
}

}  // namespace xbuffer
