# Written by xbuffer/ext/python.hpp from the C++ types. Do not edit.
"""The messages of XBuffer in Python."""
from __future__ import annotations

import enum

from xbuffer import declare as _x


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


class MoveOrder(_x.Record, size=32, align=8, message="game.MoveOrder", fingerprint=0xdc334216f4a04718, to_players=True):
    player_id: int = _x.at(0, _x.u64)
    unit_id: int = _x.at(8, _x.u32)
    waypoints: _x.List[int] = _x.at(12, _x.vector(_x.i32))
    spare = _x.at(20, _x.spare(12))
