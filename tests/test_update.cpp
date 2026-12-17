// update(f): a change that takes effect whole or not at all (experimental).
//   - far from the maximum, update and edit leave the same bytes (every
//     storage kind);
//   - f returns false, throws, or an operation in it fails: the code, and the
//     buffer, its proxies and its delta stream as before;
//   - live data over the maximum: capacity_exceeded with the bytes needed;
//     freed space over it: the commit relayouts, proxies stay valid; map
//     churn at the maximum commits every step;
//   - the buffer used inside f (edit, a proxy's write, a nested update):
//     borrowed, nothing changed, nothing left recorded; touch() of f's
//     argument is ignored;
//   - no byte of another buffer reaches the image through the thread's
//     workspace;
//   - nested updates (past the cached depths), a root type relayout does not
//     take, a buffer without root or with a recorded failure;
//   - set_maximum_capacity, then the change again, after capacity_exceeded;
//   - delta streams (copy baselines with touched_only, touches baselines)
//     follow the updates, and a scalar update compares only what changed;
//   - a random script per round (abort, throw, commit) on a buffer made with
//     create(4096) and no estimate: aborts leave its bytes, commits equal an
//     in-place edit on storage that never runs out, and receivers of both
//     delta kinds follow it;
//   - update(a, b, f): both commit or neither changes (abort, throw, either
//     over its maximum, either used inside f, either's room failing after
//     the other's was made, a recorded failure, the same buffer twice);
//     which() names the buffer; overflow into a second object; random
//     two-object scripts with storage failures armed;
//   - the same paths with and without exceptions (this file builds as both).
#include "support/portable_first.hpp"  // contrib/portable first on a big-endian host
#include "xbuffer.hpp"
#include "xbuffer_receiver.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace xo = xbuffer;

namespace up {
struct Item {
    std::int32_t id{};
    std::int32_t count{};
    xo::XString note;
};
struct Hit {
    std::int32_t amount{};
    std::int32_t source{};
};
struct Heal {
    std::int64_t amount{};
};
struct Player {
    std::int64_t gold{};
    xo::XString name;
    xo::XVector<Item> items;
    xo::XMap<std::uint32_t, Item> bag;
    xo::XSet<std::int32_t> tags;
    xo::XOptional<xo::XString> title;
    xo::XVariant<Hit, Heal> last;
};
// No schema name: relayout<T>() does not take it.
struct Plain {
    std::int64_t a{};
    xo::XVector<std::int64_t> v;
    xo::XString s;
};
} // namespace up
XBUFFER_RECORD(up::Item, id, count, note)
XBUFFER_RECORD(up::Hit, amount, source)
XBUFFER_RECORD(up::Heal, amount)
XBUFFER_RECORD(up::Player, gold, name, items, bag, tags, title, last)
XBUFFER_REGISTER_SCHEMA_NAME(up::Player, "test.update.Player")
XBUFFER_RECORD(up::Plain, a, v, s)

namespace {
using up::Item;
using up::Player;
using Buffer = xo::XBuffer<Player>;
constexpr std::size_t kMax = std::size_t(64) << 10;

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "test_update FAILED: %s\n", message.c_str());
    std::exit(1);
}
void need(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

template <class T> std::uint32_t used_of(xo::XBuffer<T>& b) { return b.raw().arena()->used_end; }
template <class T> std::string image_of(xo::XBuffer<T>& b) { return std::string(b.raw().data(), used_of(b)); }

constexpr int kStorages = 6;
// 0 default, 1 Automatic, 2 relocating, 3 a pinned slot, 4 virtual memory,
// 5 fitted.
Buffer make(int storage, std::size_t maximum = kMax) {
    switch (storage) {
    case 0: return Buffer::create(4096, xo::maximum_capacity(maximum));
    case 1: return Buffer::create(4096, xo::maximum_capacity(maximum).with_growth(xo::XGrowPolicy::Automatic));
    case 2: return Buffer::create(4096, xo::relocating(maximum));
    case 3: return Buffer::create(4096, xo::maximum_capacity(maximum).with_storage(xo::XStorage::Pinned));
    case 5: return Buffer::create(4096, xo::fitted(maximum));
    default:
        return Buffer::create(4096, xo::maximum_capacity(maximum < (std::size_t(4) << 20) ? std::size_t(4) << 20 : maximum)
                                        .with_storage(xo::XStorage::Pinned));
    }
}
const char* storage_name(int storage) {
    static const char* const names[] = {"default", "automatic", "relocating", "pinned-slot", "vm", "fitted"};
    return names[storage];
}

using Mirror = std::map<std::uint32_t, std::pair<std::int32_t, std::string>>;
bool same_as(Buffer& b, const Mirror& mirror) {
    return b.read([&](const Player& p) {
        if (p.bag.size() != mirror.size()) return false;
        for (const auto& [key, value] : mirror) {
            auto it = p.bag.find(key);
            if (it == p.bag.end() || it->second.id != value.first || std::string_view(it->second.note) != value.second)
                return false;
        }
        return true;
    });
}

// One random change of a player (both twins draw the same numbers).
void change(Player& p, std::mt19937_64& r, std::uint64_t k) {
    switch (r() % 6) {
    case 0: p.gold += static_cast<std::int64_t>(r() % 100); break;
    case 1: p.name = std::string(r() % 200, char('a' + k % 26)); break;
    case 2: {
        Item item;
        item.id = static_cast<std::int32_t>(k);
        p.items.push_back(item);
        p.items.back().note = std::string(r() % 64, 'i');
    } break;
    case 3:
        if (!p.items.empty()) p.items.pop_back();
        break;
    case 4: {
        auto& v = p.bag[static_cast<std::uint32_t>(r() % 64)];
        v.id = static_cast<std::int32_t>(k);
        v.note = std::string(r() % 300, char('A' + k % 26));
    } break;
    default: (void)p.bag.erase(static_cast<std::uint32_t>(r() % 64)); break;
    }
}

// Far from the maximum, update and an edit with room made first leave the
// same bytes.
void same_as_edit(int storage) {
    const std::size_t maximum = std::size_t(1) << 20;
    Buffer u = make(storage, maximum), e = make(storage, maximum);
    std::mt19937_64 ru(11), re(11);
    for (std::uint64_t k = 0; k < 3000; ++k) {
        const xo::XUpdateResult r = u.update([&](Player& p) { change(p, ru, k); });
        need(bool(r), std::string(storage_name(storage)) + ": update failed: " + r.error().message);
        need(e.edit([&](Player& p) { change(p, re, k); }, 4096), std::string(storage_name(storage)) + ": edit failed");
        if (image_of(u) != image_of(e))
            fail(std::string(storage_name(storage)) + ": step " + std::to_string(k) + ": update and edit differ");
    }
    need(u.ok() && e.ok(), "same_as_edit: a failure was recorded");
    std::printf("  same as edit %-11s used=%u\n", storage_name(storage), used_of(u));
}

// f returns false, throws, or an operation in it fails: nothing changed.
void nothing_changed(int storage) {
    Buffer b = make(storage);
    auto root = b.root();
    root.name() = "before";
    root.items().resize(4);
    root.items()[2].note() = "two";
    const auto image = image_of(b);
    const std::string at = storage_name(storage);
    const auto unchanged = [&](const std::string& what) {
        need(image_of(b) == image, at + ": " + what + ": the buffer changed");
        need(b.ok(), at + ": " + what + ": a failure was recorded");
        need(!b.raw().pinned(), at + ": " + what + ": left pinned");
        need(root.items()[2].note().copy() == "two", at + ": " + what + ": a proxy reads the wrong value");
    };

    xo::XUpdateResult r = b.update([&](Player& p) {
        p.gold = 99;
        p.name = std::string(5000, 'x');
        return false;
    });
    need(r.code() == xo::XErrc::aborted && r.needed_bytes() == 0, at + ": abort: not aborted");
    need(r.error().message.find("nothing changed") != std::string::npos, at + ": abort: message");
    unchanged("abort");
    r = b.update([&](Player& p) { return p.gold == 0; });  // a bool f that keeps
    need(bool(r), at + ": a bool f: not committed");

    // Live data over the maximum, found at the commit: the bytes it needs.
    const std::size_t maximum = b.raw().maximum_capacity();
    r = b.update([&](Player& p) { p.name = std::string(maximum + 6000, 'n'); });
    need(r.code() == xo::XErrc::capacity_exceeded, at + ": over the maximum: not capacity_exceeded");
    need(r.needed_bytes() > maximum + 6000 && r.needed_bytes() < maximum + 8000,
         at + ": over the maximum: needed " + std::to_string(r.needed_bytes()));
    unchanged("over the maximum");
    // ... past the workspace while f runs (its reservation: 4 x the
    // maximum here): a lower bound.
    xo::trim_update_workspaces();
    bool saw_failure = false;
    r = b.update([&](Player& p) {
        const std::size_t count = 4 * maximum / 4000 + 8;
        for (std::size_t i = 0; i < count && !xo::update_failed(); ++i) {
            p.items.push_back(Item{});
            p.items.back().note = std::string(4000, 'w');
        }
        saw_failure = xo::update_failed();
    });
    need(r.code() == xo::XErrc::capacity_exceeded, at + ": past the workspace: not capacity_exceeded");
    need(r.needed_bytes() > kMax, at + ": past the workspace: needed " + std::to_string(r.needed_bytes()));
#if XBUFFER_NO_EXCEPTIONS
    need(saw_failure, at + ": update_failed() did not see the failure");
#else
    need(!saw_failure, at + ": f ran on after a throw");
#endif
    unchanged("past the workspace");

#if !XBUFFER_NO_EXCEPTIONS
    bool thrown = false;
    try {
        (void)b.update([&](Player& p) {
            p.gold = 7;
            p.items.push_back(Item{});
            throw std::runtime_error("from f");
        });
    } catch (const std::runtime_error&) {
        thrown = true;
    }
    need(thrown, at + ": the exception did not propagate");
    unchanged("throw");
    r = b.update([&](Player& p) {
        p.gold = 8;
        throw xo::XException(xo::XErrc::invalid_argument, "from f");
    });
    need(r.code() == xo::XErrc::invalid_argument, at + ": an XException: not its code");
    unchanged("XException");
#endif
    // Still usable: an update and an edit commit.
    r = b.update([&](Player& p) { p.gold = 5; });
    need(bool(r) && root.gold() == 5, at + ": after the failures: update did not commit");
    need(b.edit([&](Player& p) { p.gold = 6; }) && root.gold() == 6, at + ": after the failures: edit failed");
    const xo::XStatus status = b.update([&](Player& p) { p.gold = 1; });
    need(bool(status), at + ": XStatus conversion");
}

// A buffer near its maximum with most of it freed: bag[0] holds a 4000-byte
// note, the rest was erased; the compact image is about 6 KB.
Buffer near_limit(int storage) {
    Buffer b = make(storage);
    auto root = b.root();
    auto bag = root.bag();
    bag[0u].note() = std::string(4000, 's');
    std::uint32_t key = 1;
    while (kMax - used_of(b) >= 3500) {
        auto v = bag[key];
        v.id() = static_cast<std::int32_t>(key);
        v.note() = std::string(1000, char('a' + key % 26));
        ++key;
    }
    for (std::uint32_t k = 1; k < key; ++k) (void)bag.erase(k);
    root.items().resize(8);
    root.items()[3].note() = "third";
    root.items()[3].id() = 3;
    need(b.ok(), "near_limit: setup failed");
    return b;
}

// Freed space over the maximum: the commit relayouts; proxies taken before
// read and write the right objects.
void relayout_at_commit(int storage) {
    const std::string at = storage_name(storage);
    Buffer b = near_limit(storage);
    auto root = b.root();
    auto third = root.items()[3];
    auto big = root.bag()[0u];
    const auto used = used_of(b);
    const auto epoch = b.raw().epoch();
    const xo::XUpdateResult r = b.update([&](Player& p) { p.items[5].note = std::string(6000, 'r'); });
    need(bool(r), at + ": relayout at commit: " + r.error().message);
    need(b.raw().epoch() != epoch && used_of(b) < used, at + ": relayout at commit: not relayouted");
    need(third.note().copy() == "third" && third.id() == 3, at + ": an element proxy after the commit");
    need(big.note().copy() == std::string(4000, 's'), at + ": a map value proxy after the commit");
    third.note() = "3";
    need(b.ok() && b.read([](const Player& p) { return std::string_view(p.items[3].note) == "3"; }),
         at + ": a write through a proxy after the commit");
    need(root.items()[5].note().copy() == std::string(6000, 'r'), at + ": the committed value");
}

// Map churn at the maximum through update: every step commits (about a third
// of the maximum is live, the rest fills with freed notes).
void churn(int storage, std::uint64_t steps) {
    const std::string at = storage_name(storage);
    Buffer b = make(storage);
    Mirror mirror;
    std::mt19937_64 r(7);
    std::uint64_t relayouts = 0;
    for (std::uint64_t k = 0; k < steps; ++k) {
        const auto key = static_cast<std::uint32_t>(r() % 160);
        const bool erase = r() % 4 == 0;
        const std::string note(r() % 300, char('a' + k % 26));
        const auto used = used_of(b);
        const auto epoch = b.raw().epoch();
        const xo::XUpdateResult res = b.update([&](Player& p) {
            if (erase) {
                (void)p.bag.erase(key);
            } else {
                auto& v = p.bag[key];
                v.id = static_cast<std::int32_t>(k);
                v.note = note;
            }
        });
        if (!res) fail(at + ": churn step " + std::to_string(k) + ": " + res.error().message);
        if (erase) mirror.erase(key);
        else mirror[key] = {static_cast<std::int32_t>(k), note};
        if (b.raw().epoch() != epoch && used_of(b) < used) ++relayouts;
        if (k % 4096 == 0) need(same_as(b, mirror), at + ": churn: differs from the mirror");
    }
    need(relayouts > 0, at + ": churn: the maximum was never reached");
    need(same_as(b, mirror) && b.ok(), at + ": churn: differs from the mirror at the end");
    std::printf("  churn %-11s steps=%llu relayouts=%llu used=%u\n", at.c_str(), static_cast<unsigned long long>(steps),
                static_cast<unsigned long long>(relayouts), used_of(b));
}

// The buffer itself used inside f: borrowed, nothing changed, nothing left
// recorded.
void home_inside_f() {
    Buffer b = make(1);
    auto root = b.root();
    root.name() = "home";
    auto image = image_of(b);
    const auto refused = [&](const std::string& what, const xo::XUpdateResult& r) {
        need(r.code() == xo::XErrc::borrowed, what + ": not borrowed (" + std::string(xo::to_string(r.code())) + ")");
        need(image_of(b) == image, what + ": the buffer changed");
        need(b.ok() && !b.raw().pinned(), what + ": left failed or pinned");
    };
    refused("edit in f", b.update([&](Player& p) {
        p.gold = 1;
        need(!b.edit([](Player& q) { q.gold = 2; }), "edit in f: entered");
    }));
    refused("a proxy write in f", b.update([&](Player& p) {
        p.gold = 1;
        root.gold() = 3;
    }));
    refused("a container proxy write in f", b.update([&](Player& p) {
        p.gold = 1;
        root.items().push_back(up::Item{});
    }));
    // A proxy read in f reads nothing (f would compute from a value the
    // commit replaces): refused too.
    refused("a proxy read in f", b.update([&](Player& p) {
        p.gold = 1;
        need(root.gold() == 0 && root.name().copy().empty(), "a proxy read in f: read a value");
    }));
    xo::XUpdateResult r = b.update([&](Player& p) { p.gold = 4; });
    need(bool(r) && root.gold() == 4, "after the refusals: not committed");
    // A nested update of the same buffer is refused; the outer one commits.
    r = b.update([&](Player& p) {
        p.gold = 5;
        const xo::XUpdateResult inner = b.update([](Player& q) { q.gold = 6; });
        need(inner.code() == xo::XErrc::borrowed, "nested update of the same buffer: not borrowed");
    });
    need(bool(r) && root.gold() == 5, "nested update of the same buffer: the outer did not commit");
    // In a pin scope: refused.
    need(b.edit([&](Player&) {
        need(b.update([](Player& q) { q.gold = 7; }).code() == xo::XErrc::borrowed, "update in edit: not borrowed");
    }), "update in edit: the edit failed");
    need(root.gold() == 5, "update in edit: changed");
    // A proxy made in f resolves once the update ends; used in f, it fails
    // the update.
    r = b.update([&](Player& p) {
        root = b.root();
        p.gold = 9;
    });
    need(bool(r) && root.gold() == 9, "a proxy made in f: not live afterwards");
    image = image_of(b);
    refused("a proxy made in f, used in f", b.update([&](Player& p) {
        p.gold = 1;
        auto now = b.root();
        need(now.gold() == 0, "a proxy made in f: read a value");
    }));
}

// The same on a buffer that never had a proxy, so no control block: the
// update lends it without one (a bare loan); a block made inside f (a
// proxy, a recorded failure) is lent too, and the update fails when it was
// used. Afterwards the buffer works as usual.
void home_inside_f_without_block() {
    for (int storage = 0; storage < 5; ++storage) {
        const std::string at = storage_name(storage);
        auto fresh = [&] {
            Buffer b = make(storage);
            need(b.edit([](Player& p) { p.name = "home"; }), at + ": setup");
            return b;
        };
        const auto refused = [&](const std::string& what, Buffer& b, const std::string& image,
                                 const xo::XUpdateResult& r) {
            need(r.code() == xo::XErrc::borrowed,
                 at + ": " + what + ": not borrowed (" + std::string(xo::to_string(r.code())) + ")");
            need(image_of(b) == image, at + ": " + what + ": the buffer changed");
            need(b.ok() && !b.raw().pinned(), at + ": " + what + ": left failed or pinned");
        };
        {
            Buffer b = fresh();
            xo::XUpdateResult r = b.update([](Player& p) { p.gold = 4; });
            need(bool(r) && b.read([](const Player& p) { return p.gold; }) == 4, at + ": plain update");
            r = b.update([](Player& p) {
                p.gold = 5;
                return false;
            });
            need(r.code() == xo::XErrc::aborted && b.read([](const Player& p) { return p.gold; }) == 4,
                 at + ": aborted");
            need(b.edit([](Player& p) { p.gold = 6; }), at + ": edit after updates");
            need(b.root().gold() == 6, at + ": proxy after updates");
        }
        {
            Buffer b = fresh();
            const auto image = image_of(b);
            refused("edit in f", b, image, b.update([&](Player& p) {
                p.gold = 1;
                need(!b.edit([](Player& q) { q.gold = 2; }), at + ": edit in f: entered");
            }));
            need(bool(b.update([](Player& p) { p.gold = 3; })), at + ": after edit in f");
        }
        {
            Buffer b = fresh();
            const auto image = image_of(b);
            refused("a proxy made and written in f", b, image, b.update([&](Player& p) {
                p.gold = 1;
                b.root().gold() = 3;
            }));
            need(b.root().gold() == 0, at + ": a proxy written in f: changed");
        }
        {
            Buffer b = fresh();
            const auto image = image_of(b);
            refused("a proxy made and read in f", b, image, b.update([&](Player& p) {
                p.gold = 1;
                need(b.root().gold() == 0, at + ": a proxy read in f: read a value");
            }));
        }
        {
            // Made in f and kept: live once the update has committed.
            Buffer b = fresh();
            std::optional<decltype(b.root())> kept;
            xo::XUpdateResult r = b.update([&](Player& p) {
                kept.emplace(b.root());
                p.gold = 9;
            });
            need(bool(r) && kept->gold() == 9, at + ": a proxy made in f: not live afterwards");
            kept->gold() = 10;
            need(b.read([](const Player& p) { return p.gold; }) == 10, at + ": a proxy made in f: write lost");
        }
        {
            // A reset in f ends the content: the update fails, the reset stays.
            Buffer b = fresh();
            const xo::XUpdateResult r = b.update([&](Player& p) {
                p.gold = 1;
                (void)b.reset();
            });
            need(!r, at + ": a reset in f: committed");
            need(b.ok() && !b.raw().pinned(), at + ": a reset in f: left failed or pinned");
            need(bool(b.update([](Player& p) { p.gold = 2; })), at + ": after a reset in f");
        }
    }
}

// Nested updates of different buffers, past the cached depths.
void nesting() {
    constexpr int depth = 7;
    Buffer bs[depth];
    for (auto& b : bs) b = make(0);
    std::function<void(int)> level = [&](int i) {
        if (i == depth) return;
        const xo::XUpdateResult r = bs[i].update([&](Player& p) {
            p.gold = i + 1;
            p.name = std::string(100 * (i + 1), 'd');
            level(i + 1);
            p.items.push_back(Item{i, i, {}});
        });
        need(bool(r), "nesting: level " + std::to_string(i) + ": " + r.error().message);
    };
    level(0);
    for (int i = 0; i < depth; ++i) {
        auto root = bs[i].root();
        need(root.gold() == i + 1 && root.name().size() == std::size_t(100 * (i + 1)) && root.items().size() == 1,
             "nesting: level " + std::to_string(i) + ": wrong content");
    }
    // An inner abort leaves the outer change alone.
    const xo::XUpdateResult r = bs[0].update([&](Player& p) {
        p.gold = 100;
        need(bs[1].update([](Player& q) {
            q.gold = 200;
            return false;
        }).code() == xo::XErrc::aborted, "nesting: inner abort");
    });
    need(bool(r) && bs[0].root().gold() == 100 && bs[1].root().gold() == 2, "nesting: inner abort changed something");
    xo::trim_update_workspaces();
    need(bool(bs[2].update([](Player& p) { p.gold = 3; })), "after trim_update_workspaces: update failed");
}

// The thread's workspace held another buffer's content: blocks an update
// takes from the tail hold zeros, never those bytes.
void no_bytes_of_another() {
    Buffer a = make(1, std::size_t(1) << 20);
    need(bool(a.update([](Player& p) { p.name = std::string(50000, 'X'); })), "another: the first update failed");
    Buffer b = make(1, std::size_t(1) << 20);
    Buffer e = make(1, std::size_t(1) << 20);
    const auto grow = [](Player& p) {
        p.items.push_back(Item{});  // capacity 4: three slots left as they are
        p.bag[1u].id = 1;
    };
    need(bool(b.update(grow)), "another: the second update failed");
    need(e.edit(grow, 4096), "another: the edit failed");
    need(image_of(b).find("XXXXXXXX") == std::string::npos, "another: bytes of another buffer in the image");
    need(image_of(b) == image_of(e), "another: differs from an edit");
}

// Live data over the maximum: raise it and run the change again (the
// business's explicit choice).
void raise_and_retry(int storage) {
    const std::string at = std::string("raise and retry, ") + storage_name(storage);
    Buffer b = make(storage);
    const std::size_t maximum = b.raw().maximum_capacity();
    const auto change = [&](Player& p) { p.name = std::string(maximum + 10000, 'g'); };
    xo::XUpdateResult r = b.update(change);
    need(r.code() == xo::XErrc::capacity_exceeded, at + ": not capacity_exceeded");
    const auto image = image_of(b);
    need(b.edit([&](Player&) {
        need(b.set_maximum_capacity(r.needed_bytes() + 4096).code() == xo::XErrc::borrowed, at + ": raised in edit");
    }), at + ": the edit failed");
    need(b.set_maximum_capacity(16).code() == xo::XErrc::invalid_argument, at + ": lowered below the size");
    need(image_of(b) == image && b.raw().maximum_capacity() == maximum, at + ": a refusal changed something");
    const xo::XStatus raised = b.set_maximum_capacity(r.needed_bytes() + 4096);
    need(bool(raised), at + ": raise failed: " + (raised ? std::string() : raised.error().message));
    need(image_of(b) == image && b.raw().maximum_capacity() == r.needed_bytes() + 4096, at + ": the raise changed the content");
    r = b.update(change);
    need(bool(r), at + ": the retry failed: " + r.error().message);
    need(b.root().name().size() == maximum + 10000 && b.ok(), at + ": the retry's value");
}

// A root type relayout does not take; a buffer without root; a failed one.
void other_roots() {
    auto b = xo::XBuffer<up::Plain>::create(4096, xo::maximum_capacity(kMax));
    xo::XUpdateResult r = b.update([](up::Plain& p) {
        for (int i = 0; i < 1000; ++i) p.v.push_back(i);
    });
    need(bool(r) && b.root().v().size() == 1000, "unnamed root: update failed");
    // Freed space over the maximum cannot be relayouted: capacity_exceeded
    // with the workspace's used bytes (live: about 47 KB).
    r = b.update([](up::Plain& p) {
        p.s = std::string(30000, 'a');
        for (int i = 0; i < 100; ++i) p.v.push_back(i);  // v moves past s
        p.s = std::string(30008, 'b');                   // s moves past v
    });
    need(r.code() == xo::XErrc::capacity_exceeded && r.needed_bytes() > kMax,
         "unnamed root: over the maximum: " + std::string(xo::to_string(r.code())) + ", needed " +
             std::to_string(r.needed_bytes()));
    need(b.root().v().size() == 1000 && b.root().s().size() == 0 && b.ok(), "unnamed root: changed");

    Buffer none;
    need(none.update([](Player&) {}).code() == xo::XErrc::no_root, "no buffer: not no_root");
    Buffer failed = make(0);
    failed.root().items()[100].id() = 1;  // out of range: recorded
    need(failed.update([](Player& p) { p.gold = 1; }).code() == xo::XErrc::out_of_range,
         "a failed buffer: not its failure");
    failed.clear_error();
    need(bool(failed.update([](Player& p) { p.gold = 1; })), "after clear_error: update failed");
}

// A delta stream follows the updates: copy baselines (touched_only) and
// touches baselines; aborted and failed updates send nothing; a scalar
// update compares only its words.
void deltas(bool touches, bool at_limit) {
    const std::string at = std::string(touches ? "touches" : "copy") + (at_limit ? " at the limit" : "");
    Buffer s = at_limit ? near_limit(0) : make(1, std::size_t(1) << 20);
    auto rx = Buffer::create(4096, xo::maximum_capacity(std::size_t(1) << 20));
    xo::XDeltaBaseline base(touches ? xo::XDeltaRecord::touches : xo::XDeltaRecord::copy, 5);
    xo::XDeltaOptions options;
    options.touched_only = !touches;
    xo::XDeltaCursor cursor;
    std::string d;
    std::mt19937_64 r(3);
    std::uint64_t small = 0;
    const auto send = [&](const std::string& what) {
        const xo::XDeltaStats stats = s.save_delta_into(d, base, options);
        if (!stats.empty) {
            const xo::XStatus applied = rx.raw().try_apply_delta_verified<Player>(d, cursor);
            need(applied.has_value(), at + ": " + what + ": apply failed: " + applied.error().message);
        }
        need(image_of(rx) == image_of(s), at + ": " + what + ": the receiver differs");
        return stats;
    };
    (void)send("first");
    for (std::uint64_t k = 0; k < 2000; ++k) {
        const int kind = static_cast<int>(r() % 10);
        xo::XUpdateResult res;
        if (kind == 0) {
            res = s.update([&](Player& p) {
                p.gold += 1;
                p.name = std::string(300, 'z');
                return false;
            });
            need(res.code() == xo::XErrc::aborted, at + ": abort");
        } else if (kind == 1) {
            res = s.update([&](Player& p) {
                p.gold += 1;
                s.touch(p.gold);  // f's argument: ignored
            });
            need(bool(res), at + ": scalar update: " + res.error().message);
            const xo::XDeltaStats stats = send("scalar");
            need(stats.compared_bytes <= 64 * 4, at + ": scalar update compared " + std::to_string(stats.compared_bytes));
            ++small;
            continue;
        } else {
            std::mt19937_64 rr(r());
            res = s.update([&](Player& p) { change(p, rr, k); });
            if (!at_limit) need(bool(res), at + ": update: " + res.error().message);
        }
        (void)send("step " + std::to_string(k));
    }
    need(small > 0 && s.ok(), at + ": no scalar step");
    std::printf("  deltas %-22s used=%u\n", at.c_str(), used_of(s));
}
struct Thrown {};
// A random script of 1 to 10 operations; `stop_at` >= 0 throws before that
// one (with exceptions).
void script(Player& p, std::uint64_t seed, int stop_at) {
    std::mt19937_64 r(seed);
    const int ops = 1 + static_cast<int>(r() % 10);
    for (int k = 0; k < ops; ++k) {
#if !XBUFFER_NO_EXCEPTIONS
        if (k == stop_at) throw Thrown{};
#else
        (void)stop_at;
#endif
        switch (r() % 13) {
        case 0: p.gold += static_cast<std::int64_t>(r() % 1000) - 500; break;
        case 1: p.name = std::string(r() % 300, char('a' + r() % 26)); break;
        case 2: {
            auto& it = p.items.emplace_back();
            it.id = static_cast<std::int32_t>(r() % 100000);
            it.count = 1;
            it.note = std::string(r() % 60, 'n');
        } break;
        case 3:
            if (!p.items.empty()) p.items.erase(p.items.begin() + static_cast<std::ptrdiff_t>(r() % p.items.size()));
            break;
        case 4:
            if (!p.items.empty()) p.items[r() % p.items.size()].count += 1;
            break;
        case 5:
            if (!p.items.empty()) p.items[r() % p.items.size()].note = std::string(r() % 80, 'm');
            break;
        case 6: {
            auto& v = p.bag[static_cast<std::uint32_t>(r() % 64)];
            v.id = static_cast<std::int32_t>(r() % 7);
            v.note = std::string(r() % 40, 'b');
        } break;
        case 7: (void)p.bag.erase(static_cast<std::uint32_t>(r() % 64)); break;
        case 8: p.tags.insert(static_cast<std::int32_t>(r() % 200)); break;
        case 9: (void)p.tags.erase(static_cast<std::int32_t>(r() % 200)); break;
        case 10:
            if (r() % 2) p.title = std::string(r() % 50, 't');
            else p.title.reset();
            break;
        case 11:
            if (r() % 2) p.last.emplace<up::Hit>(static_cast<std::int32_t>(r() % 100), 1);
            else p.last.emplace<up::Heal>(static_cast<std::int64_t>(r() % 100));
            break;
        default:
            if (r() % 8 == 0) p.items.clear();
            break;
        }
        while (p.items.size() > 300) p.items.erase(p.items.begin());
    }
}

void fuzz(int rounds) {
    Buffer home = Buffer::create(4096);  // default storage, no estimate
    Buffer ref = Buffer::create(4096, xo::maximum_capacity(std::size_t(64) << 20).with_growth(xo::XGrowPolicy::Automatic));
    xo::XDeltaBaseline touches_base(xo::XDeltaRecord::touches), copy_base;
    Buffer held1 = Buffer::create(4096, xo::maximum_capacity(std::size_t(64) << 20));
    Buffer held2 = Buffer::create(4096, xo::maximum_capacity(std::size_t(64) << 20));
    xo::XDeltaCursor c1, c2;
    xo::XReceiver<xo::XLink::from_server> rx(xo::maximum_capacity(std::size_t(64) << 20));
    xo::XDeltaOptions touched;
    touched.touched_only = true;
    std::string d;
    std::mt19937_64 rng(42);
    int committed = 0, aborted = 0, thrown = 0;
    for (int i = 0; i < rounds; ++i) {
        const std::string at = "fuzz round " + std::to_string(i);
        const std::uint64_t seed = rng();
        const int mode = static_cast<int>(rng() % 20);  // 0-2 abort, 3-5 throw, the rest commit
        const std::string before = image_of(home);
        int stop_at = -1;
#if !XBUFFER_NO_EXCEPTIONS
        if (mode >= 3 && mode <= 5) stop_at = static_cast<int>(rng() % 6);
#endif
        xo::XUpdateResult r(xo::XErrc::unspecified);
        bool threw = false;
#if !XBUFFER_NO_EXCEPTIONS
        try {
#endif
            r = home.update([&](Player& p) {
                script(p, seed, stop_at);
                return mode > 2;
            });
#if !XBUFFER_NO_EXCEPTIONS
        } catch (const Thrown&) {
            threw = true;
        }
#endif
        if (threw || r.code() == xo::XErrc::aborted) {
            threw ? ++thrown : ++aborted;
            need(image_of(home) == before && home.ok(), at + ": an abort changed the buffer");
            continue;
        }
        need(bool(r), at + ": " + r.error().message);
        ++committed;
        need(ref.edit([&](Player& p) { script(p, seed, -1); }), at + ": the reference edit failed");
        if (image_of(home) != image_of(ref)) {
            const std::string x = image_of(home), y = image_of(ref);
            std::size_t k = 0;
            while (k < x.size() && k < y.size() && x[k] == y[k]) ++k;
            fail(at + ": the commit differs from an in-place edit: used " + std::to_string(x.size()) + " vs " +
                 std::to_string(y.size()) + ", first difference at " + std::to_string(k) + ", mode " +
                 std::to_string(mode));
        }
        home.save_delta_into(d, touches_base);
        if (!d.empty()) need(bool(rx.apply_delta(held1, d, c1)), at + ": touches delta rejected");
        home.save_delta_into(d, copy_base, touched);
        if (!d.empty()) need(bool(rx.apply_delta(held2, d, c2)), at + ": copy delta rejected");
        need(image_of(held1) == image_of(home) && image_of(held2) == image_of(home), at + ": a receiver differs");
    }
    need(committed > 0 && aborted > 0, "fuzz: no commit or no abort");
    std::printf("  fuzz rounds=%d committed=%d aborted=%d thrown=%d used=%u\n", rounds, committed, aborted, thrown,
                used_of(home));
}
// update(a, b, f): every failure leaves both buffers' bytes.
void two_objects() {
    Buffer a = make(0), b = make(5);  // default and fitted, 64 KiB maxima
    auto pa = a.root(), pb = b.root();
    pa.name() = "player";
    pa.items().resize(3);
    pa.items()[1].note() = "sword";
    pb.name() = "mailbox";
    const auto unchanged = [&](const std::string& what, const std::string& ia, const std::string& ib) {
        need(image_of(a) == ia && image_of(b) == ib, what + ": a buffer changed");
        need(a.ok() && b.ok() && !a.raw().pinned() && !b.raw().pinned(), what + ": failed or pinned");
    };
    std::string ia = image_of(a), ib = image_of(b);

    // Overflow transfer: the item leaves a and lands in b in one change.
    xo::XUpdateResult r = xo::update(a, b, [](Player& p, Player& m) {
        m.items.push_back(p.items[1]);
        p.items.erase(p.items.begin() + 1);
        p.gold -= 10;
    });
    need(bool(r) && r.which() == xo::XUpdateResult::npos, "two: transfer: " + r.error().message);
    need(pa.items().size() == 2 && pa.gold() == -10 && pb.items().size() == 1 && pb.items()[0].note().copy() == "sword",
         "two: transfer: wrong content");
    ia = image_of(a), ib = image_of(b);

    r = xo::update(a, b, [](Player& p, Player& m) {
        p.gold = 1;
        m.name = std::string(5000, 'm');
        return false;
    });
    need(r.code() == xo::XErrc::aborted && r.which() == xo::XUpdateResult::npos, "two: abort");
    need(r.error().message.rfind("update(a, b, f): ", 0) == 0, "two: abort message: " + r.error().message);
    unchanged("two: abort", ia, ib);

    for (int over = 0; over < 2; ++over) {
        r = xo::update(a, b, [&](Player& p, Player& m) {
            p.gold = 2;
            m.gold = 2;
            (over == 0 ? p : m).name = std::string(kMax + 3000, 'o');
        });
        need(r.code() == xo::XErrc::capacity_exceeded && r.which() == std::size_t(over) && r.needed_bytes() > kMax,
             "two: over the maximum of " + std::to_string(over) + ": " + r.error().message);
        need(r.error().message.find(over == 0 ? "buffer a" : "buffer b") != std::string::npos, "two: over: message");
        unchanged("two: over the maximum", ia, ib);
    }
    for (int lent = 0; lent < 2; ++lent) {
        r = xo::update(a, b, [&](Player& p, Player& m) {
            p.gold = 3;
            m.gold = 3;
            (lent == 0 ? pa : pb).gold() = 4;
        });
        need(r.code() == xo::XErrc::borrowed && r.which() == std::size_t(lent), "two: a proxy write in f");
        unchanged("two: a proxy write in f", ia, ib);
    }
    r = xo::update(a, a, [](Player&, Player&) {});
    need(r.code() == xo::XErrc::invalid_argument && r.which() == xo::XUpdateResult::npos, "two: the same buffer twice");
    pb.items()[100].id() = 1;  // out of range: recorded on b
    r = xo::update(a, b, [](Player& p, Player&) { p.gold = 5; });
    need(r.code() == xo::XErrc::out_of_range && r.which() == 1, "two: a recorded failure");
    b.clear_error();
    unchanged("two: a recorded failure", ia, ib);
#if !XBUFFER_NO_EXCEPTIONS
    bool thrown = false;
    try {
        (void)xo::update(a, b, [](Player& p, Player& m) {
            p.gold = 6;
            m.items.push_back(Item{});
            throw std::runtime_error("from f");
        });
    } catch (const std::runtime_error&) {
        thrown = true;
    }
    need(thrown, "two: the exception did not propagate");
    unchanged("two: throw", ia, ib);
#endif

    // b's room fails after a's was made (a's virtual memory enables its
    // pages; b, on a slot, cannot take the larger one): both keep their
    // bytes; then the same change commits. f's growth happens in warm
    // workspaces (a first run, aborted), so the armed failure meets the
    // rooms. (A buffer can also move there and keep its bytes, as grow()
    // moves it.)
    Buffer c = make(4), v = Buffer::create(4096);  // v: a movable slot (default maximum)
    need(v.raw().storage_kind() == xo::XStorageKind::MovableSlot, "two: v is not on a movable slot");
    auto pc = c.root(), pv = v.root();
    pc.name() = std::string(2000, 'c');
    pv.name() = std::string(2000, 'v');
    const auto grow_both = [](Player& p, Player& q) {
        p.name = std::string(300000, 'C');
        q.name = std::string(20000, 'V');  // past v's slot
    };
    need(xo::update(c, v, [&](Player& p, Player& q) { grow_both(p, q); return false; }).code() == xo::XErrc::aborted,
         "two: warm-up");
    const std::string ic = image_of(c), iv = image_of(v);
    const std::size_t room_before = c.raw().get_size();
    xo::detail::fail_next_vm_operation(xo::detail::VmOperation::Reserve);
    r = xo::update(c, v, grow_both);
    xo::detail::clear_vm_failures();
    need(r.code() == xo::XErrc::out_of_storage && r.which() == 1,
         "two: b's room failed: " + std::string(xo::to_string(r.code())) + " which " + std::to_string(r.which()));
    need(image_of(c) == ic && image_of(v) == iv && c.ok() && v.ok(), "two: b's room failed: a buffer changed");
    need(c.raw().get_size() > room_before, "two: b's room failed: a's room was not made first");
    need(pc.name().size() == 2000 && pv.name().size() == 2000, "two: b's room failed: a proxy reads the wrong value");
    r = xo::update(c, v, grow_both);
    need(bool(r) && pc.name().size() == 300000 && pv.name().size() == 20000, "two: after the failure: " + r.error().message);

    // Touches deltas of both follow, and a scalar change compares only its
    // words.
    xo::XDeltaBaseline ta(xo::XDeltaRecord::touches), tb(xo::XDeltaRecord::touches);
    auto ha = Buffer::create(4096), hb = Buffer::create(4096);
    xo::XDeltaCursor ka, kb;
    xo::XReceiver<xo::XLink::from_server> rx(xo::maximum_capacity(std::size_t(64) << 20));
    std::string d;
    const auto follow = [&] {
        a.save_delta_into(d, ta);
        if (!d.empty()) need(bool(rx.apply_delta(ha, d, ka)), "two: a's delta rejected");
        b.save_delta_into(d, tb);
        if (!d.empty()) need(bool(rx.apply_delta(hb, d, kb)), "two: b's delta rejected");
        need(image_of(ha) == image_of(a) && image_of(hb) == image_of(b), "two: a receiver differs");
    };
    follow();
    need(bool(xo::update(a, b, [](Player& p, Player& m) {
        m.items.push_back(p.items[0]);
        p.items.erase(p.items.begin());
    })), "two: second transfer");
    follow();
    need(bool(xo::update(a, b, [](Player& p, Player& m) { p.gold += 1; m.gold += 1; })), "two: scalar");
    a.save_delta_into(d, ta);
    need(!d.empty() && d.size() < 200, "two: a scalar change sent " + std::to_string(d.size()) + " bytes");
    need(bool(rx.apply_delta(ha, d, ka)), "two: scalar delta rejected");
    b.save_delta_into(d, tb);
    need(bool(rx.apply_delta(hb, d, kb)), "two: scalar delta of b rejected");
    need(image_of(ha) == image_of(a) && image_of(hb) == image_of(b), "two: a receiver differs after the scalar change");
}

// Random two-object scripts: aborts, throws, and storage failures armed
// before the update leave both buffers' bytes; commits equal in-place edits.
void fuzz_two(int rounds) {
    Buffer a = Buffer::create(4096), b = Buffer::create(256, xo::fitted());
    const auto big = xo::maximum_capacity(std::size_t(64) << 20).with_growth(xo::XGrowPolicy::Automatic);
    Buffer ra = Buffer::create(4096, big), rb = Buffer::create(4096, big);
    std::mt19937_64 rng(43);
    int committed = 0, kept = 0, failed = 0;
    static const xo::detail::VmOperation armed[3] = {xo::detail::VmOperation::Reserve, xo::detail::VmOperation::Enable,
                                                     xo::detail::VmOperation::Prepare};
    for (int i = 0; i < rounds; ++i) {
        const std::string at = "fuzz two round " + std::to_string(i);
        const std::uint64_t sa = rng(), sb = rng();
        const int mode = static_cast<int>(rng() % 20);  // 0-1 abort, 2-3 throw, 4-6 a failure armed, the rest commit
        const std::string ia = image_of(a), ib = image_of(b);
        int stop_at = -1;
#if !XBUFFER_NO_EXCEPTIONS
        if (mode == 2 || mode == 3) stop_at = static_cast<int>(rng() % 6);
#endif
        if (mode >= 4 && mode <= 6) xo::detail::fail_next_vm_operation(armed[rng() % 3]);
        xo::XUpdateResult r(xo::XErrc::unspecified);
        bool threw = false;
#if !XBUFFER_NO_EXCEPTIONS
        try {
#endif
            r = xo::update(a, b, [&](Player& p, Player& q) {
                script(p, sa, -1);
                script(q, sb, stop_at);
                return mode > 1;
            });
#if !XBUFFER_NO_EXCEPTIONS
        } catch (const Thrown&) {
            threw = true;
        }
#endif
        xo::detail::clear_vm_failures();
        need(a.ok() && b.ok() && !a.raw().pinned() && !b.raw().pinned(), at + ": failed or pinned");
        if (threw || !r) {
            need(image_of(a) == ia && image_of(b) == ib, at + ": a round that did not commit changed a buffer");
            need(threw || r.code() == xo::XErrc::aborted || (mode >= 4 && mode <= 6),
                 at + ": unexpected " + std::string(xo::to_string(r.code())));
            (threw || r.code() == xo::XErrc::aborted) ? ++kept : ++failed;
            continue;
        }
        ++committed;
        need(ra.edit([&](Player& p) { script(p, sa, -1); }) && rb.edit([&](Player& p) { script(p, sb, -1); }),
             at + ": a reference edit failed");
        need(image_of(a) == image_of(ra) && image_of(b) == image_of(rb), at + ": a commit differs from an in-place edit");
    }
    need(committed > 0 && kept > 0 && failed > 0, "fuzz two: an outcome never happened");
    std::printf("  fuzz two rounds=%d committed=%d kept=%d failed=%d used=%u/%u\n", rounds, committed, kept, failed,
                used_of(a), used_of(b));
}
} // namespace

int main() {
    for (int storage = 0; storage < kStorages; ++storage) {
        same_as_edit(storage);
        nothing_changed(storage);
        if (storage != 4) relayout_at_commit(storage);  // 4: a maximum of 4 MiB
        raise_and_retry(storage);
    }
    for (int storage : {0, 1, 2, 3, 5}) churn(storage, 60000);
    home_inside_f();
    home_inside_f_without_block();
    no_bytes_of_another();
    nesting();
    other_roots();
    for (bool touches : {false, true})
        for (bool at_limit : {false, true}) deltas(touches, at_limit);
    fuzz(20000);
    two_objects();
    fuzz_two(10000);
    std::printf("test_update: OK\n");
    return 0;
}
