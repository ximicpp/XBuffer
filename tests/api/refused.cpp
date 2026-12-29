// What must not compile. Each case is one build with -DCASE_<name>; CMakeLists.txt has the error it must print.
// -DCASE_none builds, which shows that the other cases fail for their reason only.
#ifdef CASE_without_big_endian
#undef XBUFFER_BIG_ENDIAN
#endif
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/xbuffer.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

using namespace xbuffer;

struct Hero {
    std::uint32_t id;
    XString name;
};
struct Unit {
    std::uint64_t id;
    std::int64_t gold;
    XVector<Hero> heroes;
    XMap<std::uint32_t, std::int32_t> items;
};
XBUFFER_RECORD(Hero, id, name)
XBUFFER_RECORD(Unit, id, gold, heroes, items)
XBUFFER_MESSAGE(Unit, "test.Unit")

#ifdef CASE_float_key
struct FloatKey {
    XMap<float, int> map;
};
FloatKey float_key;
#endif
#ifdef CASE_bool_key
struct BoolKey {
    XMap<bool, int> map;
};
BoolKey bool_key;
#endif
#ifdef CASE_no_record
struct Unlisted {
    int value;
};
XBUFFER_MESSAGE(Unlisted, "test.Unlisted")
static_assert(fingerprint<Unlisted>() != 0);
#endif
#ifdef CASE_no_message
static_assert(fingerprint<Hero>() != 0);
#endif
#ifdef CASE_bad_name
XBUFFER_MESSAGE(Hero, "not a name")
#endif
#ifdef CASE_open_enum
enum Open { one, two };
struct OpenEnum {
    Open value;
};
XBUFFER_RECORD(OpenEnum, value)
XBUFFER_MESSAGE(OpenEnum, "test.OpenEnum")
static_assert(fingerprint<OpenEnum>() != 0);
#endif
#ifdef CASE_char_enum
enum class Letter : char { a = 'a' };
struct CharEnum {
    Letter value;
};
XBUFFER_RECORD(CharEnum, value)
XBUFFER_MESSAGE(CharEnum, "test.CharEnum")
static_assert(fingerprint<CharEnum>() != 0);
#endif
#ifdef CASE_const_field
struct ConstField {
    const bool value;
};
XBUFFER_RECORD(ConstField, value)
XBUFFER_MESSAGE(ConstField, "test.ConstField")
static_assert(fingerprint<ConstField>() != 0);
#endif
#ifdef CASE_wide_character
struct WideCharacter {
    wchar_t value;
};
XBUFFER_RECORD(WideCharacter, value)
XBUFFER_MESSAGE(WideCharacter, "test.WideCharacter")
static_assert(fingerprint<WideCharacter>() != 0);
#endif
#ifdef CASE_pointer
struct Pointer {
    const char* value;
};
XBUFFER_RECORD(Pointer, value)
XBUFFER_MESSAGE(Pointer, "test.Pointer")
static_assert(fingerprint<Pointer>() != 0);
#endif
#ifdef CASE_evolved_size
struct Larger {
    std::uint32_t id;
    XString name;
    std::uint32_t level;
};
XBUFFER_RECORD(Larger, id, name, level)
XBUFFER_EVOLVES(Larger, Hero)
#endif

// Version 1, and later versions that break one rule each.
struct Stats1 {
    std::uint32_t attack;
    XSpare<8> spare;
};
struct City1 {
    std::uint64_t id;
    std::uint32_t level;
    std::uint8_t kind;
    XSpare<16> spare;
    Stats1 stats;
};
XBUFFER_RECORD(Stats1, attack, spare)
XBUFFER_RECORD(City1, id, level, kind, spare, stats)
#ifdef CASE_none
struct Stats2 {
    std::uint32_t attack;
    std::uint32_t defense;
    XSpare<4> spare;
};
struct City2 {
    std::uint64_t id;
    std::uint32_t level;
    std::uint8_t kind;
    bool open;
    std::uint16_t walls;
    XOptional<std::int32_t> tax;
    XSpare<5> spare;
    Stats2 stats;
};
XBUFFER_RECORD(Stats2, attack, defense, spare)
XBUFFER_RECORD(City2, id, level, kind, open, walls, tax, spare, stats)
XBUFFER_EVOLVES(Stats2, Stats1)
XBUFFER_EVOLVES(City2, City1)
#endif
#ifdef CASE_evolved_itself
XBUFFER_EVOLVES(City1, City1)
#endif
#ifdef CASE_evolved_field_gone
struct NameChanged {
    std::uint32_t strength;
    std::uint32_t defense;
    XSpare<4> spare;
};
XBUFFER_RECORD(NameChanged, strength, defense, spare)
XBUFFER_EVOLVES(NameChanged, Stats1)
#endif
#ifdef CASE_evolved_field_moved
struct Moved {
    std::uint32_t defense;
    std::uint32_t attack;
    XSpare<4> spare;
};
XBUFFER_RECORD(Moved, defense, attack, spare)
XBUFFER_EVOLVES(Moved, Stats1)
#endif
#ifdef CASE_evolved_field_type
struct TypeChanged {
    std::int32_t attack;
    XSpare<8> spare;
};
XBUFFER_RECORD(TypeChanged, attack, spare)
XBUFFER_EVOLVES(TypeChanged, Stats1)
#endif
#ifdef CASE_evolved_record_inside  // Stats2 does not say that it is a later version of Stats1
struct Stats2 {
    std::uint32_t attack;
    std::uint32_t defense;
    XSpare<4> spare;
};
struct City2 {
    std::uint64_t id;
    std::uint32_t level;
    std::uint8_t kind;
    XSpare<16> spare;
    Stats2 stats;
};
XBUFFER_RECORD(Stats2, attack, defense, spare)
XBUFFER_RECORD(City2, id, level, kind, spare, stats)
XBUFFER_EVOLVES(City2, City1)
#endif
#ifdef CASE_evolved_other_line  // from City2 to City3 the field `defense` in `stats` becomes another one
struct Stats2 {
    std::uint32_t attack;
    std::uint32_t defense;
    XSpare<4> spare;
};
struct Stats2b {
    std::uint32_t attack;
    std::uint32_t speed;
    XSpare<4> spare;
};
template <class STATS>
struct City {
    std::uint64_t id;
    std::uint32_t level;
    std::uint8_t kind;
    XSpare<16> spare;
    STATS stats;
};
XBUFFER_RECORD(Stats2, attack, defense, spare)
XBUFFER_RECORD(Stats2b, attack, speed, spare)
XBUFFER_RECORD(City<Stats2>, id, level, kind, spare, stats)
XBUFFER_RECORD(City<Stats2b>, id, level, kind, spare, stats)
XBUFFER_EVOLVES(Stats2, Stats1)
XBUFFER_EVOLVES(Stats2b, Stats1)
XBUFFER_EVOLVES(City<Stats2>, City1)
XBUFFER_EVOLVES(City<Stats2b>, City<Stats2>)
#endif
#ifdef CASE_evolved_from_padding  // the bytes in front of `level` were padding, not XSpare
struct Padded1 {
    std::uint8_t kind;
    std::uint32_t level;
    XSpare<4> spare;
};
struct Padded2 {
    std::uint8_t kind;
    std::uint8_t walls;
    std::uint32_t level;
    XSpare<4> spare;
};
XBUFFER_RECORD(Padded1, kind, level, spare)
XBUFFER_RECORD(Padded2, kind, walls, level, spare)
XBUFFER_EVOLVES(Padded2, Padded1)
#endif
#ifdef CASE_evolved_container
struct WithoutName {
    std::uint32_t attack;
    XSpare<20> spare;
    std::uint32_t last;
};
struct WithName {
    std::uint32_t attack;
    XOptional<XString> name;
    XSpare<4> spare;
    std::uint32_t last;
};
XBUFFER_RECORD(WithoutName, attack, spare, last)
XBUFFER_RECORD(WithName, attack, name, spare, last)
XBUFFER_EVOLVES(WithName, WithoutName)
#endif
#ifdef CASE_evolved_padding
struct Gap {
    std::uint32_t attack;
    std::uint8_t kind;
    std::uint32_t defense;
};
XBUFFER_RECORD(Gap, attack, kind, defense)
XBUFFER_EVOLVES(Gap, Stats1)
#endif
#ifdef CASE_evolved_padding_inside
struct Part {
    std::uint16_t number;
    std::uint8_t kind;
};
struct GapInside {
    std::uint32_t attack;
    std::array<Part, 2> parts;
};
XBUFFER_RECORD(Part, number, kind)
XBUFFER_RECORD(GapInside, attack, parts)
XBUFFER_EVOLVES(GapInside, Stats1)
#endif

#ifdef CASE_fixed_container
std::size_t write_hero(std::span<std::byte> out, const Hero& hero) { return write_fixed(out, hero); }
#endif
#ifdef CASE_fixed_no_message
std::size_t write_stats(std::span<std::byte> out, const Stats1& stats) { return write_fixed(out, stats); }
#endif
#ifdef CASE_fixed_on_big_endian
XBUFFER_MESSAGE(Stats1, "test.Stats")
std::size_t write_stats(std::span<std::byte> out, const Stats1& stats) { return write_fixed(out, stats); }
#endif
#ifdef CASE_fixed_temporary
XBUFFER_MESSAGE(Stats1, "test.Stats")
const Stats1* view_stats() { return view_fixed<XLink::trusted, Stats1>(std::string("bytes")); }
#endif

#ifdef CASE_missing_field
struct MissingField {
    std::uint32_t id;
    std::uint32_t level;
    std::uint32_t gold;
};
XBUFFER_RECORD(MissingField, id, gold)
XBUFFER_MESSAGE(MissingField, "test.MissingField")
static_assert(fingerprint<MissingField>() != 0);
#endif
#ifdef CASE_missing_last_field
struct MissingLastField {
    std::uint64_t id;
    std::uint32_t level;
    std::uint32_t gold;
};
XBUFFER_RECORD(MissingLastField, id, level)
XBUFFER_MESSAGE(MissingLastField, "test.MissingLastField")
static_assert(fingerprint<MissingLastField>() != 0);
#endif
#ifdef CASE_missing_small_field
struct MissingSmallField {  // it lies in what would be padding without it
    std::uint32_t id;
    bool alive;
    bool ready;
};
XBUFFER_RECORD(MissingSmallField, id, alive)
XBUFFER_MESSAGE(MissingSmallField, "test.MissingSmallField")
static_assert(fingerprint<MissingSmallField>() != 0);
#endif
#ifdef CASE_field_order
struct FieldOrder {
    std::uint32_t id;
    std::uint32_t level;
};
XBUFFER_RECORD(FieldOrder, level, id)
XBUFFER_MESSAGE(FieldOrder, "test.FieldOrder")
static_assert(fingerprint<FieldOrder>() != 0);
#endif
#ifdef CASE_field_twice
struct FieldTwice {
    std::uint32_t id;
    std::uint32_t level;
};
XBUFFER_RECORD(FieldTwice, id, id)
XBUFFER_MESSAGE(FieldTwice, "test.FieldTwice")
static_assert(fingerprint<FieldTwice>() != 0);
#endif
#ifdef CASE_base_class
struct BaseClass : Hero {
    std::uint32_t level;
};
XBUFFER_RECORD(BaseClass, id, name, level)
XBUFFER_MESSAGE(BaseClass, "test.BaseClass")
static_assert(fingerprint<BaseClass>() != 0);
#endif
#ifdef CASE_bit_field
struct BitField {
    std::uint32_t id;
    std::uint32_t level : 8;
};
XBUFFER_RECORD(BitField, id)
XBUFFER_MESSAGE(BitField, "test.BitField")
static_assert(fingerprint<BitField>() != 0);
#endif
#ifdef CASE_packed
#pragma pack(push, 1)
struct Packed {
    std::uint8_t kind;
    std::uint32_t id;
};
#pragma pack(pop)
XBUFFER_RECORD(Packed, kind, id)
XBUFFER_MESSAGE(Packed, "test.Packed")
static_assert(fingerprint<Packed>() != 0);
#endif
#ifdef CASE_aligned_field
struct AlignedField {
    std::uint32_t id;
    alignas(8) std::uint32_t level;
};
XBUFFER_RECORD(AlignedField, id, level)
XBUFFER_MESSAGE(AlignedField, "test.AlignedField")
static_assert(fingerprint<AlignedField>() != 0);
#endif
#ifdef CASE_contains_itself
struct Tree {
    std::uint32_t id;
    XVector<Tree> children;
};
XBUFFER_RECORD(Tree, id, children)
XBUFFER_MESSAGE(Tree, "test.Tree")
static_assert(fingerprint<Tree>() != 0);
#endif
#ifdef CASE_empty_array
struct EmptyArray {
    std::uint32_t id;
    std::array<std::uint32_t, 0> none;
};
XBUFFER_RECORD(EmptyArray, id, none)
XBUFFER_MESSAGE(EmptyArray, "test.EmptyArray")
static_assert(fingerprint<EmptyArray>() != 0);
#endif
#ifdef CASE_client_padding
struct ClientPadding {
    std::uint64_t id;
    std::uint32_t level;
};
XBUFFER_RECORD(ClientPadding, id, level)
XBUFFER_CLIENT_MESSAGE(ClientPadding, "test.ClientPadding")
static_assert(fingerprint<ClientPadding>() != 0);
#endif
#ifdef CASE_key_padding
struct PaddedKey {
    std::uint32_t zone;
    std::uint8_t kind;
};
struct KeyPadding {
    XMap<PaddedKey, std::uint32_t> map;
};
XBUFFER_RECORD(PaddedKey, zone, kind)
XBUFFER_RECORD(KeyPadding, map)
XBUFFER_MESSAGE(KeyPadding, "test.KeyPadding")
static_assert(fingerprint<KeyPadding>() != 0);
#endif
#ifdef CASE_key_with_float
struct Point {
    float x;
    float y;
};
struct KeyWithFloat {
    XMap<Point, std::uint32_t> map;
};
XBUFFER_RECORD(Point, x, y)
XBUFFER_RECORD(KeyWithFloat, map)
XBUFFER_MESSAGE(KeyWithFloat, "test.KeyWithFloat")
static_assert(fingerprint<KeyWithFloat>() != 0);
#endif
#ifdef CASE_spare_in_list
struct SpareInList {
    XVector<XSpare<8>> list;
};
XBUFFER_RECORD(SpareInList, list)
XBUFFER_MESSAGE(SpareInList, "test.SpareInList")
static_assert(fingerprint<SpareInList>() != 0);
#endif
#ifdef CASE_default_at_run_time
std::uint32_t next_id();
struct DefaultAtRunTime {
    std::uint32_t id = next_id();
};
XBUFFER_RECORD(DefaultAtRunTime, id)
XBUFFER_MESSAGE(DefaultAtRunTime, "test.DefaultAtRunTime")
XBuffer<DefaultAtRunTime> default_at_run_time;
#endif

void use(XBuffer<Unit>& unit, const XBuffer<Unit>& constant, const XReceiver<XLink::trusted>& receiver,
         XDeltaSender<Unit>& sender, std::string& text) {
#ifdef CASE_none
    (void)unit.edit([](Unit& u) { u.heroes[0] = u.heroes[1]; });
    (void)transact(unit, [](const Unit& u, XWriter& w) { return (w.write(u.gold) -= 1) >= 0; });
    text = unit.read([](const Unit& u) { return std::string(u.heroes[0].name); });
    (void)constant.pack(text);
    (void)receiver.view<Unit>(text);
    (void)sender.next(unit, text);
#endif
#ifdef CASE_copy_out
    (void)unit.edit([](Unit& u) { Hero hero = u.heroes[0]; (void)hero; });
#endif
#ifdef CASE_copy_string
    (void)unit.edit([](Unit& u) { auto name = u.heroes[0].name; (void)name; });
#endif
#ifdef CASE_copy_buffer
    XBuffer<Unit> other = constant;
#endif
#ifdef CASE_copy_sender
    XDeltaSender<Unit> other = sender;
#endif
#ifdef CASE_edit_result
    (void)unit.edit([](Unit& u) { return u.id != 0; });
#endif
#ifdef CASE_read_view
    (void)unit.read([](const Unit& u) { return u.heroes[0].name.view(); });
#endif
#ifdef CASE_read_pointer
    (void)unit.read([](const Unit& u) { return u.heroes.begin(); });
#endif
#ifdef CASE_read_iterator
    (void)unit.read([](const Unit& u) { return u.items.begin(); });
#endif
#ifdef CASE_read_reference
    (void)unit.read([](const Unit& u) -> const Hero& { return u.heroes[0]; });
#endif
#ifdef CASE_read_writes
    unit.read([](const Unit& u) { u.items[3] = 1; });
#endif
#ifdef CASE_const_borrow
    (void)constant.borrow();
#endif
#ifdef CASE_const_edit
    (void)constant.edit([](Unit&) {});
#endif
#ifdef CASE_temporary_view
    (void)receiver.view<Unit>(std::string("bytes"));
#endif
#ifdef CASE_erase_index
    (void)unit.edit([](Unit& u) { u.heroes.erase(0); });
#endif
#ifdef CASE_const_key
    (void)unit.edit([](Unit& u) { u.items.begin()->first = 3; });
#endif
#ifdef CASE_transact_undeclared
    (void)transact(unit, [](const Unit& u, XWriter&) { u.gold -= 1; return true; });
#endif
#ifdef CASE_transact_result
    (void)transact(unit, [](const Unit& u, XWriter& w) { w.write(u.gold) -= 1; });
#endif
#ifdef CASE_transact_temporary
    (void)transact(unit, [](const Unit& u, XWriter& w) { w.write(u.gold - 1); return true; });
#endif
#ifdef CASE_transact_erase_index
    (void)transact(unit, [](const Unit& u, XWriter& w) { w.erase(u.heroes, 0); return true; });
#endif
#ifdef CASE_ignored_status
    unit.edit([](Unit& u) { u.id = 1; });
#endif
    (void)unit, (void)constant, (void)receiver, (void)sender, (void)text;
}
