#pragma once

#include <xbuffer/xbuffer.hpp>
#include "common.hpp"

#include <array>
#include <cstring>
#include <span>
#include <string>
#include <type_traits>

namespace xo {
using namespace xbuffer;
struct Skill { uint32_t id, level; };
struct Item { uint32_t id; uint32_t number; uint64_t uuid; uint64_t timestamp; };
struct Position { float x, y, z; };
struct Equip { uint32_t id; uint32_t number; uint64_t uuid; uint64_t timestamp; uint32_t level; XVector<float> attributes; };
struct Character {
  uint64_t id; XString name; uint32_t level; float healthpoint, manapoint, speed; Position pos;
  XMap<uint64_t, Item> items; XVector<Position> path; XVector<float> attributes; XVector<Equip> equips; XVector<Skill> skills;
};
}  // namespace xo
XBUFFER_RECORD(xo::Skill, id, level)
XBUFFER_RECORD(xo::Item, id, number, uuid, timestamp)
XBUFFER_RECORD(xo::Position, x, y, z)
XBUFFER_RECORD(xo::Equip, id, number, uuid, timestamp, level, attributes)
XBUFFER_RECORD(xo::Character, id, name, level, healthpoint, manapoint, speed, pos, items, path, attributes, equips, skills)
XBUFFER_MESSAGE(xo::Character, "bench.cppcon2024.Character")

namespace xo {
// Most equipment has at most eight attributes. Larger equipment keeps them in the overflow vector.
struct InlineAttributes {
    std::array<float, 8> values{};
    XVector<float> overflow;
    uint32_t count = 0;

    void assign(std::span<const float> attrs) {
        if (attrs.size() > values.size()) {
            overflow.assign(attrs);
            values.fill(0);
        } else {
            if (!attrs.empty()) std::memmove(values.data(), attrs.data(), attrs.size_bytes());
            if (!overflow.empty()) overflow.clear();
            std::fill(values.begin() + attrs.size(), values.end(), 0);
        }
        count = static_cast<uint32_t>(attrs.size());
    }

    const float* begin() const {
        if (count <= values.size()) return values.data();
        if (count != overflow.size()) throw std::runtime_error("invalid equipment attribute count");
        return overflow.data();
    }
    const float* end() const { return begin() + count; }
    uint32_t size() const { return count; }
};

struct InlineEquip {
    uint32_t id, number;
    uint64_t uuid, timestamp;
    uint32_t level;
    InlineAttributes attributes;
};


struct CharacterInline {
    uint64_t id;
    XString name;
    uint32_t level;
    float healthpoint, manapoint, speed;
    Position pos;
    XMap<uint64_t, Item> items;
    XVector<Position> path;
    XVector<float> attributes;
    XVector<InlineEquip> equips;
    XVector<Skill> skills;
};
}  // namespace xo

XBUFFER_RECORD(xo::InlineAttributes, values, overflow, count)
XBUFFER_RECORD(xo::InlineEquip, id, number, uuid, timestamp, level, attributes)
XBUFFER_RECORD(xo::CharacterInline, id, name, level, healthpoint, manapoint, speed,
               pos, items, path, attributes, equips, skills)
XBUFFER_MESSAGE(xo::CharacterInline, "bench.cppcon2024.CharacterInline")

namespace xo {
template<class C>
inline void fill(C& r, const cc24::stdm::Character& c) {
  r.id = c.id; r.name = c.name.c_str(); r.level = c.level; r.healthpoint = c.healthpoint; r.manapoint = c.manapoint; r.speed = c.speed;
  r.pos = {c.pos.x, c.pos.y, c.pos.z};
  for (const auto& [k, it] : c.items)
    r.items[k] = Item{it.id, it.number, it.uuid, it.timestamp};
  for (const auto& p : c.path) r.path.push_back(xo::Position{p.x, p.y, p.z});
  for (float a : c.attributes) r.attributes.push_back(a);
  for (const auto& e : c.equips) {
    auto& x = r.equips.emplace_back(); x.id = e.id; x.number = e.number; x.uuid = e.uuid; x.timestamp = e.timestamp; x.level = e.level;
    if constexpr (std::is_same_v<C, xo::Character>) {
      for (float a : e.attributes) x.attributes.push_back(a);
    } else {
      x.attributes.assign(e.attributes);
    }
  }
  for (const auto& s : c.skills) r.skills.push_back(xo::Skill{s.id, s.level});
}

// ---- send and receive ----
// Between servers a message goes as it lies in its buffer (borrow), and the receiver trusts the server that sent it. For
// everybody else it goes in its compact form (pack), and a receiver that does not trust the sender checks all of it.
inline constexpr std::size_t LIMIT = std::size_t(1) << 24;   // of a buffer and of a message
inline constexpr XReceiver<XLink::trusted> TRUSTED{LIMIT};
inline constexpr XReceiver<XLink::untrusted> UNTRUSTED{LIMIT};

[[noreturn, gnu::noinline, gnu::cold]] inline void fail(const char* what) {
  throw std::runtime_error(std::string("xbuffer: ") + what);
}
inline void need(bool ok, const char* what) {
  if (!ok) [[unlikely]] fail(what);
}

// The bytes are copied out, as by every other format.
template<class T> void send_image(XBuffer<T>& message, std::string& out) {
  const XWire wire = message.borrow();
  need(bool(wire), "borrow");
  out.assign(reinterpret_cast<const char*>(wire.data()), wire.size());
}
template<class T> void send_compact(const XBuffer<T>& message, std::string& out) { need(bool(message.pack(out)), "pack"); }
template<class T> void receive(XBuffer<T>& target, std::string_view bytes) { need(bool(TRUSTED.load(target, bytes)), "load"); }
template<class T> void receive_checked(XBuffer<T>& target, std::string_view bytes) {
  need(bool(UNTRUSTED.load(target, bytes)), "checked load");
}
template<class T, class F> void edit(XBuffer<T>& object, F&& f) { need(bool(object.edit(f)), "edit"); }
}  // namespace xo
