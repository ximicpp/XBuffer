# Written by xbuffer/ext/python.hpp from the C++ types. Do not edit.
"""The messages of XBuffer in Python."""
from __future__ import annotations

import enum

from xbuffer import declare as _x


@_x.enum(_x.i16)
class Old(enum.IntEnum):
    old_a = 3
    old_b = 4
    # XBUFFER_CSHARP_ENUM names values outside -128 to 127.


@_x.enum(_x.u32)
class Region(enum.IntEnum):
    none = 0
    east = 1000
    west = 2147483649


@_x.enum(_x.u8)
class Mode(enum.IntEnum):
    idle = 0
    run = 1
    attack = 2
    dead = 7


@_x.enum(_x.i32)
class Level(enum.IntEnum):
    low = -5
    zero = 0
    high = 100
    # XBUFFER_CSHARP_ENUM names values outside -128 to 127.


class Pos(_x.Record, size=8, align=4):
    x: float = _x.at(0, _x.f32)
    y: float = _x.at(4, _x.f32)


class Mark(_x.Record, size=4, align=2):
    kind: int = _x.at(0, _x.u16)
    is_: int = _x.at(2, _x.u8, "is")
    more: int = _x.at(3, _x.u8)


class Item(_x.Record, size=32, align=4, start={4: 1, 18: 7}):
    id: int = _x.at(0, _x.u32)
    count: int = _x.at(4, _x.u16)
    locked: bool = _x.at(6, _x.boolean)
    star: int = _x.at(7, _x.byte)
    price: int | None = _x.at(8, _x.optional(_x.i32))
    last: Mode | None = _x.at(16, _x.optional(Mode))
    mark: Mark = _x.at(18, Mark)
    spare = _x.at(22, _x.spare(10))


class Shot(_x.Record, size=64, align=4, start={4: 1, 48: 7}):
    id: int = _x.at(0, _x.u32)
    count: int = _x.at(4, _x.u16)
    locked: bool = _x.at(6, _x.boolean)
    star: int = _x.at(7, _x.byte)
    rolls: _x.Array[int] = _x.at(8, _x.array(_x.i32, 3))
    path: _x.Array[Pos] = _x.at(20, _x.array(Pos, 2))
    table: _x.Array[_x.Array[int]] = _x.at(36, _x.array(_x.array(_x.i16, 3), 2))
    mark: Mark = _x.at(48, Mark)
    seen: _x.Array[bool] = _x.at(52, _x.array(_x.boolean, 2))
    code: _x.Array[int] = _x.at(54, _x.array(_x.char, 5))
    spare = _x.at(59, _x.spare(5))


class Hero(_x.Record, size=48, align=8, start={4: 1, 30: 248, 31: 63, 36: 9}):
    id: int = _x.at(0, _x.u32)
    alive: bool = _x.at(4, _x.boolean)
    initials: _x.Array[int] = _x.at(5, _x.array(_x.char, 3))
    name: str = _x.at(8, _x.text)
    bag: _x.List[Item] = _x.at(16, _x.vector(Item))
    power: float = _x.at(24, _x.f64)
    marks: _x.Array[int] = _x.at(32, _x.array(_x.u16, 4))
    spare = _x.at(40, _x.spare(8))


class Cell(_x.Record, size=4, align=2):
    x: int = _x.at(0, _x.i16)
    y: int = _x.at(2, _x.i16)


class Kitchen(_x.Record, size=680, align=8, start={8: 251, 9: 255, 10: 255, 11: 255, 51: 1, 68: 1, 82: 7, 100: 1, 144: 7,
              172: 1, 198: 248, 199: 63, 204: 9, 220: 1, 246: 248, 247: 63, 252: 9, 268: 1, 294: 248, 295: 63, 300: 9},
              message="kitchen.Kitchen", fingerprint=0xbc66a1a523e5eed3, to_players=True):
    i8: int = _x.at(0, _x.i8)
    u8: int = _x.at(1, _x.u8)
    i16: int = _x.at(2, _x.i16)
    u16: int = _x.at(4, _x.u16)
    old: Old = _x.at(6, Old)
    i32: int = _x.at(8, _x.i32)
    u32: int = _x.at(12, _x.u32)
    i64: int = _x.at(16, _x.i64)
    u64: int = _x.at(24, _x.u64)
    f32: float = _x.at(32, _x.f32)
    region: Region = _x.at(36, Region)
    f64: float = _x.at(40, _x.f64)
    flag: bool = _x.at(48, _x.boolean)
    letter: int = _x.at(49, _x.char)
    raw: int = _x.at(50, _x.byte)
    mode: Mode = _x.at(51, Mode)
    level: Level = _x.at(52, Level)
    pos: Pos = _x.at(56, Pos)
    item: Item = _x.at(64, Item)
    shot: Shot = _x.at(96, Shot)
    mark: Mark = _x.at(160, Mark)
    switches: _x.Array[bool] = _x.at(164, _x.array(_x.boolean, 4))
    hero: Hero = _x.at(168, Hero)
    pair: _x.Array[Hero] = _x.at(216, _x.array(Hero, 2))
    maybe_hero: Hero | None = _x.at(312, _x.optional(Hero))
    maybe: int | None = _x.at(368, _x.optional(_x.i32))
    maybe_pos: Pos | None = _x.at(376, _x.optional(Pos))
    maybe_name: str | None = _x.at(388, _x.optional(_x.text))
    title: str = _x.at(400, _x.text)
    tags: _x.Array[str] = _x.at(408, _x.array(_x.text, 2))
    quad: _x.Array[int] = _x.at(424, _x.array(_x.i32, 4))
    path: _x.Array[Pos] = _x.at(440, _x.array(Pos, 2))
    scores: _x.List[int] = _x.at(456, _x.vector(_x.i32))
    doubles: _x.List[float] = _x.at(464, _x.vector(_x.f64))
    letters: _x.List[int] = _x.at(472, _x.vector(_x.char))
    bits: _x.List[bool] = _x.at(480, _x.vector(_x.boolean))
    modes: _x.List[Mode] = _x.at(488, _x.vector(Mode))
    shots: _x.List[Shot] = _x.at(496, _x.vector(Shot))
    items: _x.List[Item] = _x.at(504, _x.vector(Item))
    maybes: _x.List[int | None] = _x.at(512, _x.vector(_x.optional(_x.i32)))
    triples: _x.List[_x.Array[int]] = _x.at(520, _x.vector(_x.array(_x.i32, 3)))
    lines: _x.List[str] = _x.at(528, _x.vector(_x.text))
    grid: _x.List[_x.List[int]] = _x.at(536, _x.vector(_x.vector(_x.i32)))
    heroes: _x.List[Hero] = _x.at(544, _x.vector(Hero))
    quests: _x.Map[int, int] = _x.at(552, _x.map_of(_x.u32, _x.i32))
    weights: _x.Map[int, float] = _x.at(560, _x.map_of(_x.u8, _x.f64))
    ledger: _x.Map[int, int] = _x.at(568, _x.map_of(_x.i64, _x.u16))
    guids: _x.Map[int, bool] = _x.at(576, _x.map_of(_x.u64, _x.boolean))
    by_level: _x.Map[Level, Shot] = _x.at(584, _x.map_of(Level, Shot))
    by_id: _x.Map[int, Hero] = _x.at(592, _x.map_of(_x.u32, Hero))
    groups: _x.Map[int, _x.List[int]] = _x.at(600, _x.map_of(_x.i16, _x.vector(_x.i64)))
    small: _x.Map[int, str] = _x.at(608, _x.map_of(_x.i8, _x.text))
    stats: _x.Map[str, int] = _x.at(616, _x.map_of(_x.text, _x.i32))
    totals: _x.Map[str, int] = _x.at(624, _x.map_of(_x.text, _x.i64))
    by_name: _x.Map[str, Hero] = _x.at(632, _x.map_of(_x.text, Hero))
    aliases: _x.Map[str, str] = _x.at(640, _x.map_of(_x.text, _x.text))
    cells: _x.Map[tuple, int] = _x.at(648, _x.map_of(Cell, _x.i32))
    areas: _x.Map[tuple, Hero] = _x.at(656, _x.map_of(Cell, Hero))
    spare = _x.at(664, _x.spare(16))


# kitchen::Badge1
_before1 = _x.version(
    16, 4,
    _x.at(0, _x.u32, "id"),
    _x.at(4, _x.spare(12), "spare"),
    before=None)


class Badge(_x.Record, size=16, align=4, before=_before1):
    id: int = _x.at(0, _x.u32)
    color: int = _x.at(4, _x.u32)
    spare = _x.at(8, _x.spare(8))


# kitchen::Profile1
_before2 = _x.version(
    56, 8,
    _x.at(0, _x.u64, "id"),
    _x.at(8, _x.text, "name"),
    _x.at(16, _before1, "badge"),
    _x.at(32, _x.spare(20), "spare"),
    before=None)


class Profile(_x.Record, size=56, align=8, before=_before2, message="kitchen.Profile", fingerprint=0x1982e9b18d6de655,
              to_players=False):
    id: int = _x.at(0, _x.u64)
    name: str = _x.at(8, _x.text)
    badge: Badge = _x.at(16, Badge)
    rank: int = _x.at(32, _x.i32)
    vip: bool = _x.at(36, _x.boolean)
    spare = _x.at(37, _x.spare(15))


class Loose(_x.Record, size=8, align=4, start={4: 3}):
    kind: int = _x.at(0, _x.u8)
    count: int = _x.at(4, _x.u32)


class Report(_x.Record, size=40, align=8, message="kitchen.Report", fingerprint=0x152c041f1f5b98b2, to_players=False):
    kind: int = _x.at(0, _x.u8)
    time: int = _x.at(8, _x.u64)
    marks: _x.List[Mark] = _x.at(16, _x.vector(Mark))
    loose: _x.List[Loose] = _x.at(24, _x.vector(Loose))
    by_id: _x.Map[int, Loose] = _x.at(32, _x.map_of(_x.u32, Loose))


class Tick(_x.Record, size=16, align=8, message="kitchen.Tick", fingerprint=0x9260fe2d72a095dd, to_players=False):
    frame: int = _x.at(0, _x.u64)
    paused: bool = _x.at(8, _x.boolean)
    spare = _x.at(9, _x.spare(7))


class Unit(_x.Record, size=36, align=4, start={16: 100}):
    id: int = _x.at(0, _x.u32)
    owner: int = _x.at(4, _x.u32)
    x: int = _x.at(8, _x.i32)
    y: int = _x.at(12, _x.i32)
    hp: int = _x.at(16, _x.i32)
    name: str = _x.at(20, _x.text)
    spare = _x.at(28, _x.spare(8))


class WorldView(_x.Record, size=32, align=8, message="game.WorldView", fingerprint=0xb64acbccc0864e2b, to_players=True):
    tick: int = _x.at(0, _x.u64)
    units: _x.List[Unit] = _x.at(8, _x.vector(Unit))
    spare = _x.at(16, _x.spare(16))
