#ifndef XBUFFER_TEST_RECEIVED_OPS_HPP
#define XBUFFER_TEST_RECEIVED_OPS_HPP

// One write on a received message, through a proxy and through a plain
// reference inside edit(), next to the same write on a std model. Shared by
// test_received_mutation (every entry on every message shape) and
// test_received_fuzz (random writes).
//
// A received compact message is the tight case for the library's room
// estimates: every container is exactly full and the image has no byte past
// its used ones, so an operation has only the room it asked for.

#include "xbuffer.hpp"
#include "experimental/xbuffer_hash_map.hpp"
#include "xbuffer_receiver.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace received {
namespace xo = xbuffer;

// Elements with heads (a string, a vector, an optional string, a map) and
// plain ones, as map keys, map values, set keys and vector elements.
struct Item {
    std::uint32_t id{};
    xo::XString name;
    xo::XVector<std::int32_t> values;
    xo::XOptional<xo::XString> note;
    xo::XMap<std::uint32_t, xo::XString> tags;
};
struct Root {
    xo::XMap<std::uint32_t, Item> items;
    xo::XMap<xo::XString, std::uint32_t> by_name;
    xo::XMap<std::uint32_t, xo::XString> names;
    xo::XMap<std::uint32_t, std::uint64_t> plain;
    xo::XSet<xo::XString> words;
    xo::XSet<std::uint32_t> ids;
    xo::XVector<Item> rows;
    xo::XVector<xo::XString> lines;
    xo::XVector<std::uint64_t> numbers;
    xo::XString title;
    xo::XHashMap<std::uint32_t, Item> table;
    xo::XHashMap<xo::XString, xo::XString> labels;
};
} // namespace received
XBUFFER_RECORD(received::Item, id, name, values, note, tags)
XBUFFER_RECORD(received::Root, items, by_name, names, plain, words, ids, rows, lines, numbers, title, table, labels)
XBUFFER_REGISTER_SCHEMA_NAME(received::Root, "test.received_ops.Root")

namespace received {

using Buffer = xo::XBuffer<Root>;

struct ItemModel {
    std::uint32_t id = 0;
    std::string name;
    std::vector<std::int32_t> values;
    std::optional<std::string> note;
    std::map<std::uint32_t, std::string> tags;
};
struct Model {
    std::map<std::uint32_t, ItemModel> items;
    std::map<std::string, std::uint32_t> by_name;
    std::map<std::uint32_t, std::string> names;
    std::map<std::uint32_t, std::uint64_t> plain;
    std::set<std::string> words;
    std::set<std::uint32_t> ids;
    std::vector<ItemModel> rows;
    std::vector<std::string> lines;
    std::vector<std::uint64_t> numbers;
    std::string title;
    std::map<std::uint32_t, ItemModel> table;
    std::map<std::string, std::string> labels;
};

// ---- content = model -----------------------------------------------------------

inline bool same_item(const Item& a, const ItemModel& b) {
    if (a.id != b.id || a.name.view() != b.name || a.values.size() != b.values.size()) return false;
    for (std::uint32_t i = 0; i < a.values.size(); ++i)
        if (a.values[i] != b.values[i]) return false;
    if (a.note.has_value() != b.note.has_value() || (b.note && a.note->view() != *b.note)) return false;
    if (a.tags.size() != b.tags.size()) return false;
    auto tag = a.tags.begin();
    for (const auto& [k, v] : b.tags) {
        if (tag->first != k || tag->second.view() != v) return false;
        ++tag;
    }
    return true;
}
// The first container that differs, or null.
inline const char* differs(const Root& r, const Model& m) {
    if (r.items.size() != m.items.size()) return "items.size";
    if (r.by_name.size() != m.by_name.size()) return "by_name.size";
    if (r.names.size() != m.names.size()) return "names.size";
    if (r.plain.size() != m.plain.size()) return "plain.size";
    if (r.words.size() != m.words.size()) return "words.size";
    if (r.ids.size() != m.ids.size()) return "ids.size";
    if (r.rows.size() != m.rows.size()) return "rows.size";
    if (r.lines.size() != m.lines.size()) return "lines.size";
    if (r.numbers.size() != m.numbers.size()) return "numbers.size";
    auto item = r.items.begin();
    for (const auto& [k, v] : m.items) {
        if (item->first != k || !same_item(item->second, v)) return "items";
        ++item;
    }
    auto by_name = r.by_name.begin();
    for (const auto& [k, v] : m.by_name) {
        if (by_name->first.view() != k || by_name->second != v) return "by_name";
        ++by_name;
    }
    auto name = r.names.begin();
    for (const auto& [k, v] : m.names) {
        if (name->first != k || name->second.view() != v) return "names";
        ++name;
    }
    auto plain = r.plain.begin();
    for (const auto& [k, v] : m.plain) {
        if (plain->first != k || plain->second != v) return "plain";
        ++plain;
    }
    auto word = r.words.begin();
    for (const auto& w : m.words) {
        if (word->view() != w) return "words";
        ++word;
    }
    auto id = r.ids.begin();
    for (const auto k : m.ids) {
        if (*id != k) return "ids";
        ++id;
    }
    for (std::uint32_t i = 0; i < r.rows.size(); ++i)
        if (!same_item(r.rows[i], m.rows[i])) return "rows";
    for (std::uint32_t i = 0; i < r.lines.size(); ++i)
        if (r.lines[i].view() != m.lines[i]) return "lines";
    for (std::uint32_t i = 0; i < r.numbers.size(); ++i)
        if (r.numbers[i] != m.numbers[i]) return "numbers";
    if (r.title.view() != m.title) return "title";
    if (r.table.size() != m.table.size()) return "table.size";
    if (r.labels.size() != m.labels.size()) return "labels.size";
    for (const auto& [k, v] : m.table)
        if (const auto it = r.table.find(k); it == r.table.end() || !same_item(it->second, v)) return "table";
    for (const auto& [k, v] : m.labels)
        if (const auto it = r.labels.find(k); it == r.labels.end() || it->second.view() != v) return "labels";
    return nullptr;
}
inline std::string differs(Buffer& b, const Model& m) {
    return b.read([&](const Root& r) {
        const char* d = differs(r, m);
        return std::string(d ? d : "");
    });
}

// ---- storage ------------------------------------------------------------------

struct Storage {
    const char* name;
    xo::XStorageKind kind;
    xo::MaximumCapacity (*cap)(std::size_t maximum);
};
// Every storage a received message can be on, and both ways it can grow. The
// maximum is above SLOT_MAX unless the caller asks for less (then Explicit
// and Automatic give pinned slots).
inline constexpr std::size_t large_maximum = std::size_t(1) << 20;
inline const Storage storages[] = {
    {"movable slot", xo::XStorageKind::MovableSlot, [](std::size_t m) { return xo::maximum_capacity(m); }},
    {"vm", xo::XStorageKind::Vm,
     [](std::size_t m) { return xo::maximum_capacity(m).with_storage(xo::XStorage::Pinned); }},
    {"automatic", xo::XStorageKind::Vm,
     [](std::size_t m) { return xo::maximum_capacity(m).with_growth(xo::XGrowPolicy::Automatic); }},
    {"relocating", xo::XStorageKind::MovableSlot, [](std::size_t m) { return xo::relocating(m); }},
    {"pinned slot", xo::XStorageKind::PinnedSlot,
     [](std::size_t m) {
         return xo::maximum_capacity(m < xo::XUntypedBuffer::SLOT_MAX ? m : xo::XUntypedBuffer::SLOT_MAX)
             .with_growth(xo::XGrowPolicy::Automatic);
     }},
};

// ---- writes ---------------------------------------------------------------------

#define XBUFFER_TEST_RECEIVED_OPS(X)                                                                 \
    X(items_try_emplace) X(items_try_emplace_value) X(items_subscript) X(items_insert_or_assign)      \
    X(by_name_try_emplace) X(by_name_subscript) X(by_name_insert_or_assign)                           \
    X(names_try_emplace) X(names_try_emplace_value) X(names_subscript) X(names_insert_or_assign)      \
    X(plain_try_emplace) X(plain_subscript) X(plain_insert_or_assign) X(plain_insert_batch)           \
    X(words_insert) X(ids_insert) X(ids_insert_batch)                                                 \
    X(rows_insert) X(rows_push_back) X(rows_emplace_back) X(rows_append) X(rows_resize) X(rows_reserve) \
    X(lines_insert) X(lines_push_back) X(lines_emplace_back) X(lines_emplace_back_value) X(lines_append) \
    X(numbers_insert) X(numbers_push_back) X(numbers_append) X(numbers_assign) X(numbers_resize)      \
    X(title_assign) X(title_append)                                                                  \
    X(items_field_assign) X(items_field_append) X(items_values_push_back) X(items_tag_assign)         \
    X(rows_field_assign) X(rows_values_insert)                                                       \
    X(items_erase) X(by_name_erase) X(names_erase) X(plain_erase) X(words_erase) X(ids_erase)         \
    X(rows_erase) X(lines_erase) X(numbers_erase) X(rows_shrink) X(numbers_shrink)                    \
    X(names_reserve)                                                                                 \
    X(table_try_emplace) X(table_try_emplace_value) X(table_subscript) X(table_insert_or_assign)      \
    X(labels_try_emplace) X(labels_subscript) X(labels_insert_or_assign)                              \
    X(table_field_assign) X(table_erase) X(labels_erase) X(table_reserve)                            \
    X(rows_copy) X(rows_assign_n) X(rows_resize_value) X(items_copy) X(names_assign_sorted)           \
    X(lines_assign_n) X(lines_assign) X(lines_resize_value) X(words_assign_sorted)           \
    X(rows_insert_range) X(lines_insert_range) X(numbers_insert_range) X(rows_insert_own)             \
    X(rows_erase_range) X(lines_erase_range) X(numbers_erase_range) X(items_erase_range)              \
    X(rows_erase_if) X(items_erase_if) X(words_insert_range) X(names_insert_range)                    \
    X(words_assign_any_order) X(names_assign_any_order) X(names_assign_own)
enum class Op {
#define X(name) name,
    XBUFFER_TEST_RECEIVED_OPS(X)
#undef X
        count
};
inline const char* name_of(Op op) {
    static const char* const names[] = {
#define X(name) #name,
        XBUFFER_TEST_RECEIVED_OPS(X)
#undef X
    };
    return names[static_cast<int>(op)];
}
inline constexpr int op_count = static_cast<int>(Op::count);
// The writes that only plain references have (no proxy entry): the last ones.
inline bool edit_only(Op op) {
    return op >= Op::rows_copy;
}

// What a write needs. `index` is a position or an element (each write takes
// it modulo what the container has, so every index is valid); `donor` lies in
// another buffer, `items` is its model.
struct Args {
    std::uint32_t key = 0;
    std::uint32_t index = 0;
    std::uint32_t count = 1;
    std::string text;
    const Root* donor = nullptr;
    const Model* donor_model = nullptr;
    std::uint32_t donor_row = 0;

    const Item& item() const { return donor->rows[donor_row]; }
    const ItemModel& item_model() const { return donor_model->rows[donor_row]; }
    const xo::XString& line() const { return donor->rows[donor_row].name; }
    const std::string& line_model() const { return donor_model->rows[donor_row].name; }
};
inline std::string key_text(std::uint32_t key) {
    // Keys below 1000 fit inline; larger ones have a block of their own.
    char text[48];
    std::snprintf(text, sizeof text, key < 1000 ? "k%06u" : "key-with-a-block-of-its-own-%06u", key);
    return text;
}

// Which elements the operations that remove by a condition take.
inline bool chosen(const Args& a, std::uint32_t id) { return (id + a.index) % 3u == 0; }
// Ascending texts and keys for the operations that take a range.
inline std::vector<std::string> texts(const Args& a) {
    std::vector<std::string> out;
    for (std::uint32_t i = 0; i < a.count; ++i) out.push_back(key_text(a.key + i) + std::string(i % 2u * 20u, 'r'));
    return out;
}
inline std::vector<std::pair<std::uint32_t, std::string>> sorted_names(const Args& a) {
    std::vector<std::pair<std::uint32_t, std::string>> out;
    for (const auto& text : texts(a)) out.emplace_back(a.key + static_cast<std::uint32_t>(out.size()), text);
    return out;
}

// The same, out of order and with some of the keys twice.
template <class T>
std::vector<T> any_order(std::vector<T> sorted, const Args& a) {
    std::vector<T> out;
    for (std::size_t i = 0; i < sorted.size(); ++i) out.push_back(sorted[(i * 7u + a.index) % sorted.size()]);
    if (!sorted.empty()) out.push_back(sorted.front());
    return out;
}
// A run [first, last) of n elements.
struct Run {
    std::uint32_t first, last;
    Run(const Args& a, std::size_t n)
        : first(a.index % (static_cast<std::uint32_t>(n) + 1u)),
          last(first + a.count % (static_cast<std::uint32_t>(n) - first + 1u)) {}
};

inline void apply(Op op, const Args& a, Model& m) {
    const auto at = [&](std::size_t n) { return n ? a.index % static_cast<std::uint32_t>(n) : 0u; };
    const auto place = [&](std::size_t n) { return static_cast<std::ptrdiff_t>(a.index % (n + 1)); };
    const auto nth = [&](auto& map) { return std::next(map.begin(), static_cast<std::ptrdiff_t>(at(map.size()))); };
    switch (op) {
        case Op::items_try_emplace:
        case Op::items_subscript: m.items.try_emplace(a.key); break;
        case Op::items_try_emplace_value: m.items.try_emplace(a.key, a.item_model()); break;
        case Op::items_insert_or_assign: m.items.insert_or_assign(a.key, a.item_model()); break;
        case Op::by_name_try_emplace: m.by_name.try_emplace(key_text(a.key), a.count); break;
        case Op::by_name_subscript: m.by_name.try_emplace(key_text(a.key)); break;
        case Op::by_name_insert_or_assign: m.by_name.insert_or_assign(key_text(a.key), a.count); break;
        case Op::names_try_emplace:
        case Op::names_subscript: m.names.try_emplace(a.key); break;
        case Op::names_try_emplace_value: m.names.try_emplace(a.key, a.text); break;
        case Op::names_insert_or_assign: m.names.insert_or_assign(a.key, a.text); break;
        case Op::plain_try_emplace: m.plain.try_emplace(a.key, a.count); break;
        case Op::plain_subscript: m.plain.try_emplace(a.key); break;
        case Op::plain_insert_or_assign: m.plain.insert_or_assign(a.key, a.count); break;
        case Op::plain_insert_batch:
            for (std::uint32_t i = 0; i < a.count; ++i) m.plain.try_emplace(a.key + i * 3u, i);
            break;
        case Op::words_insert: m.words.insert(key_text(a.key)); break;
        case Op::ids_insert: m.ids.insert(a.key); break;
        case Op::ids_insert_batch:
            for (std::uint32_t i = 0; i < a.count; ++i) m.ids.insert(a.key + i * 3u);
            break;
        case Op::rows_insert: m.rows.insert(m.rows.begin() + place(m.rows.size()), a.item_model()); break;
        case Op::rows_push_back: m.rows.push_back(a.item_model()); break;
        case Op::rows_emplace_back: m.rows.emplace_back(); break;
        case Op::rows_append:
            for (std::uint32_t i = 0; i < a.count; ++i)
                m.rows.push_back(a.donor_model->rows[i % a.donor_model->rows.size()]);
            break;
        case Op::rows_resize: m.rows.resize(m.rows.size() + a.count); break;
        case Op::rows_reserve:
        case Op::names_reserve: break;
        case Op::lines_insert: m.lines.insert(m.lines.begin() + place(m.lines.size()), a.line_model()); break;
        case Op::lines_push_back: m.lines.push_back(a.line_model()); break;
        case Op::lines_emplace_back: m.lines.emplace_back(); break;
        case Op::lines_emplace_back_value: m.lines.emplace_back(a.text); break;
        case Op::lines_append:
            m.lines.insert(m.lines.end(), a.donor_model->lines.begin(), a.donor_model->lines.begin() + a.count);
            break;
        case Op::numbers_insert: m.numbers.insert(m.numbers.begin() + place(m.numbers.size()), a.key); break;
        case Op::numbers_push_back: m.numbers.push_back(a.key); break;
        case Op::numbers_append: m.numbers.insert(m.numbers.end(), a.count, a.key); break;
        case Op::numbers_assign: m.numbers.assign(a.count, a.key); break;
        case Op::numbers_resize: m.numbers.resize(m.numbers.size() + a.count); break;
        case Op::title_assign: m.title = a.text; break;
        case Op::title_append: m.title += a.text; break;
        case Op::items_field_assign: if (!m.items.empty()) nth(m.items)->second.name = a.text; break;
        case Op::items_field_append: if (!m.items.empty()) nth(m.items)->second.name += a.text; break;
        case Op::items_values_push_back:
            if (!m.items.empty()) nth(m.items)->second.values.push_back(static_cast<std::int32_t>(a.key));
            break;
        case Op::items_tag_assign: if (!m.items.empty()) nth(m.items)->second.tags.insert_or_assign(a.count % 4u, a.text); break;
        case Op::rows_field_assign: if (!m.rows.empty()) m.rows[at(m.rows.size())].name = a.text; break;
        case Op::rows_values_insert:
            if (!m.rows.empty()) {
                auto& values = m.rows[at(m.rows.size())].values;
                values.insert(values.begin() + static_cast<std::ptrdiff_t>(a.count % (values.size() + 1)),
                              static_cast<std::int32_t>(a.key));
            }
            break;
        case Op::items_erase: if (!m.items.empty()) m.items.erase(nth(m.items)); break;
        case Op::by_name_erase: if (!m.by_name.empty()) m.by_name.erase(nth(m.by_name)); break;
        case Op::names_erase: if (!m.names.empty()) m.names.erase(nth(m.names)); break;
        case Op::plain_erase: if (!m.plain.empty()) m.plain.erase(nth(m.plain)); break;
        case Op::words_erase: if (!m.words.empty()) m.words.erase(nth(m.words)); break;
        case Op::ids_erase: if (!m.ids.empty()) m.ids.erase(nth(m.ids)); break;
        case Op::rows_erase: if (!m.rows.empty()) m.rows.erase(m.rows.begin() + at(m.rows.size())); break;
        case Op::lines_erase: if (!m.lines.empty()) m.lines.erase(m.lines.begin() + at(m.lines.size())); break;
        case Op::numbers_erase:
            if (!m.numbers.empty()) m.numbers.erase(m.numbers.begin() + at(m.numbers.size()));
            break;
        case Op::rows_shrink: m.rows.resize(at(m.rows.size() + 1)); break;
        case Op::numbers_shrink: m.numbers.resize(at(m.numbers.size() + 1)); break;
        case Op::table_try_emplace:
        case Op::table_subscript: m.table.try_emplace(a.key); break;
        case Op::table_try_emplace_value: m.table.try_emplace(a.key, a.item_model()); break;
        case Op::table_insert_or_assign: m.table.insert_or_assign(a.key, a.item_model()); break;
        case Op::labels_try_emplace: m.labels.try_emplace(key_text(a.key), a.text); break;
        case Op::labels_subscript: m.labels.try_emplace(key_text(a.key)); break;
        case Op::labels_insert_or_assign: m.labels.insert_or_assign(key_text(a.key), a.text); break;
        case Op::table_field_assign: if (!m.table.empty()) nth(m.table)->second.name = a.text; break;
        case Op::table_erase: if (!m.table.empty()) m.table.erase(nth(m.table)); break;
        case Op::labels_erase: if (!m.labels.empty()) m.labels.erase(nth(m.labels)); break;
        case Op::table_reserve: break;
        case Op::rows_copy: m.rows = a.donor_model->rows; break;
        case Op::rows_assign_n: m.rows.assign(a.count, a.item_model()); break;
        case Op::names_assign_sorted:
            m.names.clear();
            for (const auto& [k, v] : sorted_names(a)) m.names.emplace(k, v);
            break;
        case Op::lines_assign_n: m.lines.assign(a.count, a.text); break;
        case Op::lines_assign:
            m.lines.assign(a.donor_model->lines.begin(), a.donor_model->lines.begin() + a.count);
            break;
        case Op::lines_resize_value: m.lines.resize(m.lines.size() + a.count, a.text); break;
        case Op::words_assign_sorted: {
            const auto words = texts(a);
            m.words = {words.begin(), words.end()};
            break;
        }
        case Op::rows_resize_value: m.rows.resize(m.rows.size() + a.count, a.item_model()); break;
        case Op::items_copy: m.items = a.donor_model->items; break;
        case Op::rows_insert_range:
            m.rows.insert(m.rows.begin() + place(m.rows.size()), a.donor_model->rows.begin(),
                          a.donor_model->rows.begin() + a.count % (a.donor_model->rows.size() + 1u));
            break;
        case Op::lines_insert_range: {
            const auto some = texts(a);
            m.lines.insert(m.lines.begin() + place(m.lines.size()), some.begin(), some.end());
            break;
        }
        case Op::numbers_insert_range: {
            const std::vector<std::uint64_t> some(a.count, a.key);
            m.numbers.insert(m.numbers.begin() + place(m.numbers.size()), some.begin(), some.end());
            break;
        }
        case Op::rows_insert_own: {
            const Run run(a, m.rows.size());
            const std::vector<ItemModel> some(m.rows.begin() + run.first, m.rows.begin() + run.last);
            m.rows.insert(m.rows.begin() + run.first, some.begin(), some.end());
            break;
        }
        case Op::rows_erase_range: {
            const Run run(a, m.rows.size());
            m.rows.erase(m.rows.begin() + run.first, m.rows.begin() + run.last);
            break;
        }
        case Op::lines_erase_range: {
            const Run run(a, m.lines.size());
            m.lines.erase(m.lines.begin() + run.first, m.lines.begin() + run.last);
            break;
        }
        case Op::numbers_erase_range: {
            const Run run(a, m.numbers.size());
            m.numbers.erase(m.numbers.begin() + run.first, m.numbers.begin() + run.last);
            break;
        }
        case Op::items_erase_range: {
            const Run run(a, m.items.size());
            m.items.erase(std::next(m.items.begin(), run.first), std::next(m.items.begin(), run.last));
            break;
        }
        case Op::rows_erase_if: std::erase_if(m.rows, [&](const ItemModel& x) { return chosen(a, x.id); }); break;
        case Op::items_erase_if: std::erase_if(m.items, [&](const auto& x) { return chosen(a, x.first); }); break;
        case Op::words_insert_range: {
            const auto some = any_order(texts(a), a);
            m.words.insert(some.begin(), some.end());
            break;
        }
        case Op::names_insert_range: {
            const auto some = any_order(sorted_names(a), a);
            m.names.insert(some.begin(), some.end());
            break;
        }
        case Op::words_assign_any_order: {
            const auto some = texts(a);
            m.words = {some.begin(), some.end()};
            break;
        }
        case Op::names_assign_any_order: {
            const auto some = sorted_names(a);
            m.names = {some.begin(), some.end()};
            break;
        }
        case Op::names_assign_own: std::erase_if(m.names, [&](const auto& x) { return chosen(a, x.first); }); break;
        case Op::count: break;
    }
}

// The key at place i of a hash map's keys in order (as the model has them).
template <class Entries, class KeyOf>
auto key_at(const Entries& entries, std::uint32_t i, KeyOf key_of) {
    std::vector<decltype(key_of(0u))> keys;
    for (std::uint32_t k = 0; k < entries.size(); ++k) keys.push_back(key_of(k));
    std::nth_element(keys.begin(), keys.begin() + i, keys.end());
    return keys[i];
}

// The same through proxies. Every result is in the buffer: ok(), error() and
// the content.
inline void apply(Op op, const Args& a, xo::XRef<Root> r) {
    const auto at = [&](std::uint32_t n) { return n ? a.index % n : 0u; };
    const auto place = [&](std::uint32_t n) { return a.index % (n + 1u); };
    const std::string key = key_text(a.key);
    const auto table_key = [&] {
        return key_at(r.table(), at(r.table().size()), [&](std::uint32_t i) { return r.table().entry(i).key().get(); });
    };
    std::vector<std::uint32_t> ids;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> pairs;
    for (std::uint32_t i = 0; i < a.count; ++i) {
        ids.push_back(a.key + i * 3u);
        pairs.emplace_back(a.key + i * 3u, i);
    }
    switch (op) {
        case Op::items_try_emplace: (void)r.items().try_emplace(a.key); break;
        case Op::items_subscript: (void)r.items()[a.key]; break;
        case Op::items_try_emplace_value: (void)r.items().try_emplace(a.key, a.item()); break;
        case Op::items_insert_or_assign: (void)r.items().insert_or_assign(a.key, a.item()); break;
        case Op::by_name_try_emplace: (void)r.by_name().try_emplace(key, a.count); break;
        case Op::by_name_subscript: (void)r.by_name()[key]; break;
        case Op::by_name_insert_or_assign: (void)r.by_name().insert_or_assign(key, a.count); break;
        case Op::names_try_emplace: (void)r.names().try_emplace(a.key); break;
        case Op::names_subscript: (void)r.names()[a.key]; break;
        case Op::names_try_emplace_value: (void)r.names().try_emplace(a.key, a.text); break;
        case Op::names_insert_or_assign: (void)r.names().insert_or_assign(a.key, a.text); break;
        case Op::plain_try_emplace: (void)r.plain().try_emplace(a.key, std::uint64_t(a.count)); break;
        case Op::plain_subscript: (void)r.plain()[a.key]; break;
        case Op::plain_insert_or_assign: (void)r.plain().insert_or_assign(a.key, std::uint64_t(a.count)); break;
        case Op::plain_insert_batch: (void)r.plain().insert(pairs); break;
        case Op::words_insert: (void)r.words().insert(key); break;
        case Op::ids_insert: (void)r.ids().insert(a.key); break;
        case Op::ids_insert_batch: (void)r.ids().insert(std::span<const std::uint32_t>(ids)); break;
        case Op::rows_insert: (void)r.rows().insert(place(r.rows().size()), a.item()); break;
        case Op::rows_push_back: (void)r.rows().push_back(a.item()); break;
        case Op::rows_emplace_back: (void)r.rows().emplace_back(); break;
        case Op::rows_append: {
            // Whole runs of the donor's rows.
            std::uint32_t left = a.count;
            while (left != 0) {
                const std::uint32_t run = left < a.donor->rows.size() ? left : a.donor->rows.size();
                if (!r.rows().append(std::span<const Item>(a.donor->rows.data(), run))) break;
                left -= run;
            }
            break;
        }
        case Op::rows_resize: (void)r.rows().resize(r.rows().size() + a.count); break;
        case Op::rows_reserve: (void)r.rows().reserve(r.rows().size() + a.count); break;
        case Op::names_reserve: (void)r.names().reserve(r.names().size() + a.count); break;
        case Op::lines_insert: (void)r.lines().insert(place(r.lines().size()), a.line()); break;
        case Op::lines_push_back: (void)r.lines().push_back(a.line()); break;
        case Op::lines_emplace_back: (void)r.lines().emplace_back(); break;
        case Op::lines_emplace_back_value: (void)r.lines().emplace_back(a.text); break;
        case Op::lines_append:
            (void)r.lines().append(std::span<const xo::XString>(a.donor->lines.data(), a.count));
            break;
        case Op::numbers_insert: (void)r.numbers().insert(place(r.numbers().size()), a.key); break;
        case Op::numbers_push_back: (void)r.numbers().push_back(a.key); break;
        case Op::numbers_append: (void)r.numbers().append(a.count, a.key); break;
        case Op::numbers_assign: {
            const std::vector<std::uint64_t> values(a.count, a.key);
            (void)r.numbers().assign(std::span<const std::uint64_t>(values));
            break;
        }
        case Op::numbers_resize: (void)r.numbers().resize(r.numbers().size() + a.count); break;
        case Op::title_assign: (void)r.title().assign(a.text); break;
        case Op::title_append: (void)r.title().append(a.text); break;
        case Op::items_field_assign:
            if (!r.items().empty()) (void)r.items().entry(at(r.items().size())).value().name().assign(a.text);
            break;
        case Op::items_field_append:
            if (!r.items().empty()) (void)r.items().entry(at(r.items().size())).value().name().append(a.text);
            break;
        case Op::items_values_push_back:
            if (!r.items().empty())
                (void)r.items().entry(at(r.items().size())).value().values().push_back(static_cast<std::int32_t>(a.key));
            break;
        case Op::items_tag_assign:
            if (!r.items().empty())
                (void)r.items().entry(at(r.items().size())).value().tags().insert_or_assign(a.count % 4u, a.text);
            break;
        case Op::rows_field_assign:
            if (!r.rows().empty()) (void)r.rows()[at(r.rows().size())].name().assign(a.text);
            break;
        case Op::rows_values_insert:
            if (!r.rows().empty()) {
                auto values = r.rows()[at(r.rows().size())].values();
                (void)values.insert(a.count % (values.size() + 1u), static_cast<std::int32_t>(a.key));
            }
            break;
        case Op::items_erase:
            if (!r.items().empty()) (void)r.items().erase(r.items().entry(at(r.items().size())).key().get());
            break;
        case Op::by_name_erase:
            if (!r.by_name().empty()) (void)r.by_name().erase(r.by_name().entry(at(r.by_name().size())).key().copy());
            break;
        case Op::names_erase:
            if (!r.names().empty()) (void)r.names().erase(r.names().entry(at(r.names().size())).key().get());
            break;
        case Op::plain_erase:
            if (!r.plain().empty()) (void)r.plain().erase(r.plain().entry(at(r.plain().size())).key().get());
            break;
        case Op::words_erase: {
            // A set's proxy has no element access for strings: find the word in the model's order.
            auto words = r.words();
            const std::uint32_t i = at(words.size());
            std::string word;
            if (!words.empty())
                (void)words.batch([&](xo::XSet<xo::XString>& s) { word = std::string((s.begin() + i)->view()); });
            if (!words.empty()) (void)words.erase(word);
            break;
        }
        case Op::ids_erase: if (!r.ids().empty()) (void)r.ids().erase(r.ids().get(at(r.ids().size()))); break;
        case Op::rows_erase: if (!r.rows().empty()) (void)r.rows().erase(at(r.rows().size())); break;
        case Op::lines_erase: if (!r.lines().empty()) (void)r.lines().erase(at(r.lines().size())); break;
        case Op::numbers_erase: if (!r.numbers().empty()) (void)r.numbers().erase(at(r.numbers().size())); break;
        case Op::rows_shrink: (void)r.rows().resize(at(r.rows().size() + 1u)); break;
        case Op::numbers_shrink: (void)r.numbers().resize(at(r.numbers().size() + 1u)); break;
        case Op::table_try_emplace: (void)r.table().try_emplace(a.key); break;
        case Op::table_subscript: (void)r.table()[a.key]; break;
        case Op::table_try_emplace_value: (void)r.table().try_emplace(a.key, a.item()); break;
        case Op::table_insert_or_assign: (void)r.table().insert_or_assign(a.key, a.item()); break;
        case Op::labels_try_emplace: (void)r.labels().try_emplace(key, a.text); break;
        case Op::labels_subscript: (void)r.labels()[key]; break;
        case Op::labels_insert_or_assign: (void)r.labels().insert_or_assign(key, a.text); break;
        case Op::table_field_assign: if (!r.table().empty()) (void)r.table()[table_key()].name().assign(a.text); break;
        case Op::table_erase: if (!r.table().empty()) (void)r.table().erase(table_key()); break;
        case Op::labels_erase:
            if (!r.labels().empty())
                (void)r.labels().erase(key_at(r.labels(), at(r.labels().size()),
                                              [&](std::uint32_t i) { return r.labels().entry(i).key().copy(); }));
            break;
        case Op::table_reserve: (void)r.table().reserve(r.table().size() + a.count); break;
        case Op::rows_copy:
        case Op::rows_assign_n:
        case Op::rows_resize_value:
        case Op::items_copy:
        case Op::names_assign_sorted:
        case Op::lines_assign_n:
        case Op::lines_assign:
        case Op::lines_resize_value:
        case Op::words_assign_sorted:
        default: break;   // edit_only
    }
}

// The same on plain references, inside edit().
inline void apply(Op op, const Args& a, Root& r) {
    const auto at = [&](std::uint32_t n) { return n ? a.index % n : 0u; };
    const auto place = [&](std::uint32_t n) { return a.index % (n + 1u); };
    const std::string key = key_text(a.key);
    const auto table_key = [&] {
        return key_at(r.table, at(r.table.size()), [&](std::uint32_t i) { return (r.table.begin() + i)->first; });
    };
    switch (op) {
        case Op::items_try_emplace: (void)r.items.try_emplace(a.key); break;
        case Op::items_subscript: (void)r.items[a.key]; break;
        case Op::items_try_emplace_value: (void)r.items.try_emplace(a.key, a.item()); break;
        case Op::items_insert_or_assign: (void)r.items.insert_or_assign(a.key, a.item()); break;
        case Op::by_name_try_emplace: (void)r.by_name.try_emplace(key, a.count); break;
        case Op::by_name_subscript: (void)r.by_name[key]; break;
        case Op::by_name_insert_or_assign: (void)r.by_name.insert_or_assign(key, a.count); break;
        case Op::names_try_emplace: (void)r.names.try_emplace(a.key); break;
        case Op::names_subscript: (void)r.names[a.key]; break;
        case Op::names_try_emplace_value: (void)r.names.try_emplace(a.key, a.text); break;
        case Op::names_insert_or_assign: (void)r.names.insert_or_assign(a.key, a.text); break;
        case Op::plain_try_emplace: (void)r.plain.try_emplace(a.key, std::uint64_t(a.count)); break;
        case Op::plain_subscript: (void)r.plain[a.key]; break;
        case Op::plain_insert_or_assign: (void)r.plain.insert_or_assign(a.key, std::uint64_t(a.count)); break;
        case Op::plain_insert_batch:
            r.plain.reserve(r.plain.size() + std::size_t(a.count));
            for (std::uint32_t i = 0; i < a.count; ++i) (void)r.plain.try_emplace(a.key + i * 3u, std::uint64_t(i));
            break;
        case Op::words_insert: (void)r.words.insert(key); break;
        case Op::ids_insert: (void)r.ids.insert(a.key); break;
        case Op::ids_insert_batch:
            r.ids.reserve(r.ids.size() + std::size_t(a.count));
            for (std::uint32_t i = 0; i < a.count; ++i) (void)r.ids.insert(a.key + i * 3u);
            break;
        case Op::rows_insert: (void)r.rows.insert(r.rows.begin() + place(r.rows.size()), a.item()); break;
        case Op::rows_push_back: r.rows.push_back(a.item()); break;
        case Op::rows_emplace_back: (void)r.rows.emplace_back(); break;
        case Op::rows_append:
            r.rows.reserve(r.rows.size() + std::size_t(a.count));
            for (std::uint32_t i = 0; i < a.count; ++i) r.rows.push_back(a.donor->rows[i % a.donor->rows.size()]);
            break;
        case Op::rows_resize: r.rows.resize(r.rows.size() + std::size_t(a.count)); break;
        case Op::rows_reserve: r.rows.reserve(r.rows.size() + std::size_t(a.count)); break;
        case Op::names_reserve: r.names.reserve(r.names.size() + std::size_t(a.count)); break;
        case Op::lines_insert: (void)r.lines.insert(r.lines.begin() + place(r.lines.size()), a.line()); break;
        case Op::lines_push_back: r.lines.push_back(a.line()); break;
        case Op::lines_emplace_back: (void)r.lines.emplace_back(); break;
        case Op::lines_emplace_back_value: (void)r.lines.emplace_back(a.text); break;
        case Op::lines_append:
            r.lines.reserve(r.lines.size() + std::size_t(a.count));
            for (std::uint32_t i = 0; i < a.count; ++i) r.lines.push_back(a.donor->lines[i]);
            break;
        case Op::numbers_insert:
            (void)r.numbers.insert(r.numbers.begin() + place(r.numbers.size()), std::uint64_t(a.key));
            break;
        case Op::numbers_push_back: r.numbers.push_back(a.key); break;
        case Op::numbers_append: {
            const std::vector<std::uint64_t> values(a.count, a.key);
            r.numbers.append_range(std::span<const std::uint64_t>(values));
            break;
        }
        case Op::numbers_assign: r.numbers.assign(a.count, std::uint64_t(a.key)); break;
        case Op::numbers_resize: r.numbers.resize(r.numbers.size() + std::size_t(a.count)); break;
        case Op::title_assign: r.title = a.text; break;
        case Op::title_append: r.title += a.text; break;
        case Op::items_field_assign: if (!r.items.empty()) (r.items.begin() + at(r.items.size()))->second.name = a.text; break;
        case Op::items_field_append: if (!r.items.empty()) (r.items.begin() + at(r.items.size()))->second.name += a.text; break;
        case Op::items_values_push_back:
            if (!r.items.empty())
                (r.items.begin() + at(r.items.size()))->second.values.push_back(static_cast<std::int32_t>(a.key));
            break;
        case Op::items_tag_assign:
            if (!r.items.empty()) (void)(r.items.begin() + at(r.items.size()))->second.tags.insert_or_assign(a.count % 4u, a.text);
            break;
        case Op::rows_field_assign: if (!r.rows.empty()) r.rows[at(r.rows.size())].name = a.text; break;
        case Op::rows_values_insert:
            if (!r.rows.empty()) {
                auto& values = r.rows[at(r.rows.size())].values;
                (void)values.insert(values.begin() + a.count % (values.size() + 1u), static_cast<std::int32_t>(a.key));
            }
            break;
        case Op::items_erase: if (!r.items.empty()) (void)r.items.erase_at(r.items.begin() + at(r.items.size())); break;
        case Op::by_name_erase:
            if (!r.by_name.empty()) (void)r.by_name.erase_at(r.by_name.begin() + at(r.by_name.size()));
            break;
        case Op::names_erase: if (!r.names.empty()) (void)r.names.erase_at(r.names.begin() + at(r.names.size())); break;
        case Op::plain_erase: if (!r.plain.empty()) (void)r.plain.erase_at(r.plain.begin() + at(r.plain.size())); break;
        case Op::words_erase:
            if (!r.words.empty()) {
                const std::string word((r.words.begin() + at(r.words.size()))->view());
                (void)r.words.erase(word);
            }
            break;
        case Op::ids_erase:
            if (!r.ids.empty()) {
                const std::uint32_t id = *(r.ids.begin() + at(r.ids.size()));
                (void)r.ids.erase(id);
            }
            break;
        case Op::rows_erase: if (!r.rows.empty()) (void)r.rows.erase(r.rows.begin() + at(r.rows.size())); break;
        case Op::lines_erase: if (!r.lines.empty()) (void)r.lines.erase(r.lines.begin() + at(r.lines.size())); break;
        case Op::numbers_erase:
            if (!r.numbers.empty()) (void)r.numbers.erase(r.numbers.begin() + at(r.numbers.size()));
            break;
        case Op::rows_shrink: r.rows.resize(at(r.rows.size() + 1u)); break;
        case Op::numbers_shrink: r.numbers.resize(at(r.numbers.size() + 1u)); break;
        case Op::table_try_emplace: (void)r.table.try_emplace(a.key); break;
        case Op::table_subscript: (void)r.table[a.key]; break;
        case Op::table_try_emplace_value: (void)r.table.try_emplace(a.key, a.item()); break;
        case Op::table_insert_or_assign: (void)r.table.insert_or_assign(a.key, a.item()); break;
        case Op::labels_try_emplace: (void)r.labels.try_emplace(key, a.text); break;
        case Op::labels_subscript: (void)r.labels[key]; break;
        case Op::labels_insert_or_assign: (void)r.labels.insert_or_assign(key, a.text); break;
        case Op::table_field_assign: if (!r.table.empty()) r.table.at(table_key()).name = a.text; break;
        case Op::table_erase: if (!r.table.empty()) (void)r.table.erase(r.table.find(table_key())); break;
        case Op::labels_erase:
            if (!r.labels.empty())
                (void)r.labels.erase(key_at(r.labels, at(r.labels.size()), [&](std::uint32_t i) {
                    return std::string((r.labels.begin() + i)->first.view());
                }));
            break;
        case Op::table_reserve: r.table.reserve(r.table.size() + a.count); break;
        case Op::rows_copy: r.rows = a.donor->rows; break;
        case Op::rows_assign_n: r.rows.assign(a.count, a.item()); break;
        case Op::names_assign_sorted: r.names.assign_sorted(sorted_names(a)); break;
        case Op::lines_assign_n: r.lines.assign(a.count, a.text); break;
        case Op::lines_assign: r.lines.assign(a.donor->lines.begin(), a.donor->lines.begin() + a.count); break;
        case Op::lines_resize_value: r.lines.resize(r.lines.size() + std::size_t(a.count), a.text); break;
        case Op::words_assign_sorted: r.words.assign_sorted(texts(a)); break;
        case Op::rows_resize_value: r.rows.resize(r.rows.size() + std::size_t(a.count), a.item()); break;
        case Op::items_copy: r.items = a.donor->items; break;
        case Op::rows_insert_range:
            (void)r.rows.insert(r.rows.begin() + place(r.rows.size()), a.donor->rows.begin(),
                                a.donor->rows.begin() + a.count % (a.donor->rows.size() + 1u));
            break;
        case Op::lines_insert_range: {
            const auto some = texts(a);
            (void)r.lines.insert(r.lines.begin() + place(r.lines.size()), some.begin(), some.end());
            break;
        }
        case Op::numbers_insert_range: {
            const std::vector<std::uint64_t> some(a.count, a.key);
            (void)r.numbers.insert(r.numbers.begin() + place(r.numbers.size()), some.begin(), some.end());
            break;
        }
        case Op::rows_insert_own: {
            const Run run(a, r.rows.size());
            (void)r.rows.insert(r.rows.begin() + run.first, r.rows.begin() + run.first, r.rows.begin() + run.last);
            break;
        }
        case Op::rows_erase_range: {
            const Run run(a, r.rows.size());
            (void)r.rows.erase(r.rows.begin() + run.first, r.rows.begin() + run.last);
            break;
        }
        case Op::lines_erase_range: {
            const Run run(a, r.lines.size());
            (void)r.lines.erase(r.lines.begin() + run.first, r.lines.begin() + run.last);
            break;
        }
        case Op::numbers_erase_range: {
            const Run run(a, r.numbers.size());
            (void)r.numbers.erase(r.numbers.begin() + run.first, r.numbers.begin() + run.last);
            break;
        }
        case Op::items_erase_range: {
            const Run run(a, r.items.size());
            (void)r.items.erase(r.items.begin() + run.first, r.items.begin() + run.last);
            break;
        }
        case Op::rows_erase_if: (void)erase_if(r.rows, [&](const Item& x) { return chosen(a, x.id); }); break;
        case Op::items_erase_if: (void)erase_if(r.items, [&](const auto& x) { return chosen(a, x.first); }); break;
        case Op::words_insert_range: {
            const auto some = any_order(texts(a), a);
            r.words.insert(some.begin(), some.end());
            break;
        }
        case Op::names_insert_range: {
            const auto some = any_order(sorted_names(a), a);
            r.names.insert(some.begin(), some.end());
            break;
        }
        case Op::words_assign_any_order: r.words = any_order(texts(a), a); break;
        case Op::names_assign_any_order: r.names = any_order(sorted_names(a), a); break;
        case Op::names_assign_own:
            r.names = r.names | std::views::filter([&](const auto& x) { return !chosen(a, x.first); });
            break;
        case Op::count: break;
    }
}

// ---- messages -------------------------------------------------------------------

inline void fill_item(Item& to, const ItemModel& from) {
    to.id = from.id;
    to.name = from.name;
    to.values.assign_range(std::span<const std::int32_t>(from.values));
    if (from.note) (void)to.note.emplace(*from.note);
    for (const auto& [k, v] : from.tags) to.tags[k] = v;
}

// Rows to copy from, in a buffer of their own: empty and short strings, long
// ones, and containers with spare capacity (an element copied whole carries it).
class Donor {
public:
    Donor() : buffer_(Buffer::create(std::size_t(64) << 10)) {
        for (std::uint32_t i = 0; i < 8; ++i) {
            ItemModel item;
            item.id = 100 + i;
            const std::size_t length = i == 0 ? 0 : i == 1 ? 6 : 12u * i * i;
            item.name = std::string(length, static_cast<char>('a' + i));
            for (std::uint32_t k = 0; k < (i == 6 ? 700u : i * 3u % 7u); ++k) item.values.push_back(static_cast<std::int32_t>(k * i));
            if (i % 2u) item.note = std::string(i * 11u, 'n');
            for (std::uint32_t k = 0; k < i % 4u; ++k) item.tags.emplace(k * 2u, std::string(k * 17u, 't'));
            model_.rows.push_back(item);
            model_.lines.push_back(item.name);
            model_.items.emplace(i * 5u, item);
        }
        const bool filled = buffer_.edit([&](Root& r) {
            for (const auto& item : model_.rows) fill(r.rows.emplace_back(), item);
            for (const auto& [key, item] : model_.items) fill(r.items[key], item);
            for (const auto& line : model_.lines) (void)r.lines.emplace_back(line);
        });
        ok_ = filled && differs(buffer_, model_).empty();
    }
    bool ok() const { return ok_; }
    Args args(std::uint32_t row) {
        Args a;
        a.donor = &buffer_.plain_root();
        a.donor_model = &model_;
        a.donor_row = row % static_cast<std::uint32_t>(model_.rows.size());
        return a;
    }

private:
    static void fill(Item& to, const ItemModel& from) {
        if (from.id % 2u) to.name.reserve(from.name.size() + from.name.size() / 5u);
        for (const auto v : from.values) to.values.push_back(v);
        fill_item(to, from);
    }
    Buffer buffer_;
    Model model_;
    bool ok_ = false;
};

// The message of a model.
inline std::string message_of(const Model& m) {
    auto b = Buffer::create(std::size_t(4) << 10, xo::maximum_capacity(std::size_t(16) << 20)
                                                      .with_growth(xo::XGrowPolicy::Automatic));
    (void)b.edit([&](Root& r) {
        for (const auto& [k, v] : m.items) fill_item(r.items[k], v);
        for (const auto& [k, v] : m.by_name) r.by_name[k] = v;
        for (const auto& [k, v] : m.names) r.names[k] = v;
        for (const auto& [k, v] : m.plain) r.plain[k] = v;
        for (const auto& w : m.words) (void)r.words.insert(w);
        for (const auto k : m.ids) (void)r.ids.insert(k);
        for (const auto& row : m.rows) fill_item(r.rows.emplace_back(), row);
        for (const auto& line : m.lines) r.lines.emplace_back() = line;
        r.numbers.assign_range(std::span<const std::uint64_t>(m.numbers));
        r.title = m.title;
        for (const auto& [k, v] : m.table) fill_item(r.table[k], v);
        for (const auto& [k, v] : m.labels) r.labels[k] = v;
    });
    auto wire = b.try_save_compact();
    return wire ? std::move(*wire) : std::string();
}

} // namespace received

#endif
