// XString: assign, append, clear and copy give what std::string gives, for every length around the inline limit and for
// views of the string's own characters. An inline head is its characters, zero bytes, then 0x80 | length. A block is
// kept while the value fits, extended when it ends the arena, or replaced by one of the exact size; append grows
// geometrically; a failure changes nothing; a hardened build leaves nothing of an older value.
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "../xbuffer.hpp"

using namespace xbuffer;

struct Strings {
    XString first, second, last;
    XVector<XString> more;
};
XBUFFER_RECORD_DERIVED(Strings, (), first, second, last, more)
XBUFFER_REGISTER_SCHEMA_NAME(Strings, "test.string")

namespace {
XUntypedBuffer make(std::size_t bytes = 64 * 1024) {
    return XUntypedBuffer::create<Strings>(
        bytes, XUntypedBuffer::maximum_capacity(std::size_t(64) << 20).with_growth(XGrowPolicy::Automatic));
}

std::string text(std::size_t length, std::size_t seed) {
    std::string out;
    for (std::size_t i = 0; i < length; ++i) out.push_back(char(0x21 + (seed * 7 + i * 13) % 90));
    return out;
}

std::array<unsigned char, 12> head(const XString& s) {
    std::array<unsigned char, 12> bytes;
    std::memcpy(bytes.data(), &s, sizeof bytes);
    return bytes;
}

// The value, its terminator, and every byte the head or the block has after it.
void exact(const XString& s, std::string_view want) {
    assert(s.view() == want && s.size() == want.size() && s.empty() == want.empty());
    if (s.is_inline()) {
        std::array<unsigned char, 12> expect{};
        std::memcpy(expect.data(), want.data(), want.size());
        expect[11] = static_cast<unsigned char>(0x80u | want.size());
        assert(head(s) == expect);
    } else if (s.capacity() == 0) {
        assert(want.empty());
    } else {
        assert(s.c_str()[want.size()] == '\0');
#if XBUFFER_SCRUB_ERASED
        for (std::size_t i = want.size(); i <= s.capacity(); ++i) assert(s.data()[i] == '\0');
#endif
    }
}

void same_after_a_round_trip(XUntypedBuffer& buffer) {
    const auto loaded = XUntypedBuffer::load_verified<Strings>(buffer.save_verified<Strings>());
    const auto& a = buffer.root<Strings>();
    const auto& b = loaded.root<Strings>();
    exact(b.first, a.first.view());
    exact(b.second, a.second.view());
    exact(b.last, a.last.view());
    assert(a.more.size() == b.more.size());
    for (std::uint32_t i = 0; i < a.more.size(); ++i) exact(b.more[i], a.more[i].view());
}

void every_old_and_new_length() {
    auto buffer = make();
    auto& root = buffer.root<Strings>();
    char source[320];
    root.more.reserve(400);  // so that s stays where it is
    for (std::size_t before : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 24, 40}) {
        for (std::size_t length : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 23, 24, 25, 39, 40, 41, 300}) {
            for (std::size_t offset = 0; offset < 8; ++offset) {
                XString& s = root.more.emplace_back();
                s = text(before, before);
                exact(s, text(before, before));
                root.more.emplace_back() = text(20, 1);  // so that the block of s does not end the arena
                const char* block = s.data();
                const std::string want = text(length, length + offset);
                std::memset(source, 0x7f, sizeof source);
                std::memcpy(source + offset, want.data(), want.size());
                s = std::string_view(source + offset, length);
                exact(s, want);
                if (length > XString::inline_max) assert(!s.is_inline());
                if (before <= XString::inline_max) {
                    if (length != 0) assert(s.is_inline() == (length <= XString::inline_max));
                } else {
                    if (length <= before) assert(s.data() == block);
                    assert(s.capacity() == std::max(before, length));
                }
            }
        }
        root.more.clear();
    }
    same_after_a_round_trip(buffer);
}

void its_own_characters() {
    auto buffer = make();
    auto& root = buffer.root<Strings>();
    for (std::size_t length = 1; length <= 40; ++length) {
        for (std::size_t from = 0; from <= length; ++from) {
            for (std::size_t count = 0; from + count <= length; ++count) {
                const std::string old = text(length, length);
                for (XString* s : {&root.first, &root.second}) {
                    s->clear();
                    *s = old;
                }
                root.first = root.first.view().substr(from, count);
                exact(root.first, std::string_view(old).substr(from, count));
                root.second.append(root.second.view().substr(from, count));
                exact(root.second, old + old.substr(from, count));
            }
        }
    }
    // The terminator too: one character more than fits, so the value moves out of the block it reads.
    for (bool at_the_end : {true, false}) {
        auto other = make();
        auto& s = other.root<Strings>().first;
        s = text(31, 1);
        if (!at_the_end) other.root<Strings>().last = text(127, 2);
        const char* block = s.data();
        s = std::string_view(s.data(), s.size() + 1);
        exact(s, text(31, 1) + '\0');
        assert((s.data() == block) == at_the_end && s.capacity() == 32);
        same_after_a_round_trip(other);
    }
}

void copies() {
    auto buffer = make();
    auto other = make();
    auto& root = buffer.root<Strings>();
    auto& foreign = other.root<Strings>();
    for (std::size_t before = 0; before <= 14; ++before) {
        for (std::size_t length = 0; length <= 14; ++length) {
            root.more.clear();
            for (int i = 0; i < 4; ++i) root.more.emplace_back() = text(i < 3 ? before : 0, before);
            root.second = foreign.second = text(length, length);
            root.more[0] = root.second;         // a copy
            root.more[1] = root.second.view();  // what it has to equal
            root.more[2] = foreign.second;      // from another buffer
            root.more[3] = root.more[0];        // into a head without a value
            for (const XString& s : root.more) exact(s, text(length, length));
            if (root.more[0].is_inline()) assert(head(root.more[0]) == head(root.more[1]));
            exact(foreign.second, text(length, length));
        }
        same_after_a_round_trip(buffer);
    }
}

void random_changes() {
    auto buffer = make();
    auto& root = buffer.root<Strings>();
    constexpr std::uint32_t strings = 24;
    std::vector<std::string> model(strings);
    for (std::uint32_t i = 0; i < strings; ++i) root.more.emplace_back();
    std::mt19937 rng(20261022);
    for (int step = 0; step < 200000; ++step) {
        const auto i = std::uint32_t(rng() % strings);
        XString& s = root.more[i];
        std::string& m = model[i];
        const auto kind = rng() % 16;
        if (kind < 9) {  // short pieces cross the inline limit; long ones force growth
            const std::string piece = text(rng() % 4 == 0 ? rng() % 200 : rng() % 12, rng() % 90);
            s.append(piece);
            m.append(piece);
        } else if (kind < 12) {
            const std::size_t from = rng() % (m.size() + 1), count = rng() % (m.size() + 1 - from);
            s.append(s.view().substr(from, count));
            m.append(std::string(m, from, count));
        } else if (kind == 12 || m.size() > 4000) {
            s.clear();
            m.clear();
        } else if (kind == 13) {
            m = text(rng() % 60, rng() % 90);
            s = m;
        } else {
            s += "+=";
            m += "+=";
        }
        exact(s, m);
    }
    same_after_a_round_trip(buffer);
}

// Blocks are looked at from outside: the bytes in use, and the free blocks.
std::uint64_t live(const XBufferCore& b) {
    return b.arena()->used_end - b.free_block_bytes() - b.free_directory().bytes;
}
std::uint32_t block_of(std::size_t length) { return std::uint32_t((length + 1 + 7) & ~std::size_t(7)); }

void blocks() {
    // A value that does not fit: one block of the exact size, and the old one is free (or holds the free directory).
    auto buffer = make();
    auto& root = buffer.root<Strings>();
    root.first = text(63, 1);
    root.last = text(127, 2);
    const auto old = std::uint32_t(root.first.data() - buffer.data());
    const auto before = live(buffer);
    root.first = text(512, 3);
    exact(root.first, text(512, 3));
    exact(root.last, text(127, 2));
    assert(root.first.capacity() == 512 && live(buffer) == before + block_of(512) - block_of(63));
    bool is_free = buffer.free_directory().offset == old && buffer.free_directory().bytes == block_of(63);
    buffer.for_each_free_block([&](XBufferCore::WireHole hole) { is_free |= hole.offset == old && hole.bytes == block_of(63); });
    assert(is_free);
    same_after_a_round_trip(buffer);

    // The last block of the arena: extended in place, nothing freed.
    auto tail = make();
    auto& s = tail.root<Strings>().first;
    s = text(31, 1);
    const char* block = s.data();
    const auto used = tail.arena()->used_end;
    s = text(200, 2);
    exact(s, text(200, 2));
    assert(s.data() == block && s.capacity() == 200 && tail.free_block_count() == 0);
    assert(tail.arena()->used_end == used + block_of(200) - block_of(31));

    // append at least doubles: 10,000 characters one by one take few blocks.
    std::string model;
    int moves = 0;
    s.clear();
    tail.root<Strings>().last = text(20, 1);
    for (int i = 0; i < 10000; ++i) {
        if (i % 100 == 0) tail.root<Strings>().last = text(20 + std::size_t(i) / 10, 1);
        block = s.data();
        s.append("x");
        model.push_back('x');
        moves += s.data() != block;
    }
    exact(s, model);
    assert(moves <= 12);
}

#if !XBUFFER_NO_EXCEPTIONS  // without them: test_no_exceptions.cpp
template <class Error, class Operation>
bool throws(Operation&& operation) {
    try {
        operation();
    } catch (const Error&) {
        return true;
    }
    return false;
}

void failures_change_nothing() {
    const std::string too_long(65536, 'z');
    // The arena is full; or the system refuses the memory (with the block at the end of the arena, and not).
    for (int kind = 0; kind < 3; ++kind) {
        auto buffer = kind == 0 ? XUntypedBuffer::create<Strings>(32768, XUntypedBuffer::maximum_capacity(32768)) : make(4096);
        auto& root = buffer.root<Strings>();
        root.first = text(31, 1);
        if (kind != 1) root.last = text(127, 2);
        const auto before = head(root.first);
        if (kind != 0) detail::fail_next_vm_operation(detail::VmOperation::Enable);
        assert(throws<XBadAlloc>([&] { root.first = too_long; }));
        detail::clear_vm_failures();
        assert(head(root.first) == before);
        exact(root.first, text(31, 1));
        if (kind != 1) exact(root.last, text(127, 2));
        root.first = kind == 0 ? text(191, 3) : too_long;
        exact(root.first, kind == 0 ? text(191, 3) : too_long);
        same_after_a_round_trip(buffer);
    }
    // A string outside every buffer takes values that need no block.
    XString outside;
    const auto before = head(outside);
    outside = std::string_view();
    assert(head(outside) == before);
    assert(throws<XException>([&] { outside = text(40, 1); }) && head(outside) == before);
}
#endif

void short_moves() {
    for (std::size_t count = 1; count <= 16; ++count) {
        for (std::size_t from = 0; from <= 16; ++from) {
            for (std::size_t to = 0; to <= 16; ++to) {
                std::string expect = text(40, 1), got = expect;
                std::memmove(expect.data() + to, expect.data() + from, count);
                fixed_detail::move_short_bytes(got.data() + to, got.data() + from, count);
                assert(got == expect);
            }
        }
    }
}
}  // namespace

int main() {
    short_moves();
    every_old_and_new_length();
    its_own_characters();
    copies();
    random_changes();
    blocks();
#if !XBUFFER_NO_EXCEPTIONS
    failures_change_nothing();
#endif
    std::cout << "OK\n";
}
