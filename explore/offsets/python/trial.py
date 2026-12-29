#!/usr/bin/env python3
"""Python that reads and changes a message with offsets in place, through the calls that csharp/native.cpp has for C#.

    trial.py LIBRARY        # liboffsets_native.so, which csharp/run.sh builds

An experiment for docs/DESIGN.md, by hand and for one type of message. Python reads and writes numbers itself; everything that
takes or gives up memory is a call. NumPy, if it is there, sees a list of records without a copy.
"""
import ctypes
import sys
import time

lib = ctypes.CDLL(sys.argv[1])
u32, i32, ptr = ctypes.c_uint32, ctypes.c_int32, ctypes.c_void_p


class Control(ctypes.Structure):
    _fields_ = [("base", ptr), ("last_base", ptr), ("near8", u32), ("from8", u32), ("room8", u32), ("read", u32), ("write", u32),
                ("end", u32), ("room", u32), ("unused", u32), ("chains", ctypes.c_uint64), ("last", ptr)]


class Handle(ctypes.Structure):
    _fields_ = [("at", u32), ("size", u32)]


class UnitData(ctypes.Structure):
    _fields_ = [("id", u32), ("owner", u32), ("x", i32), ("y", i32), ("hp", i32), ("name", Handle)]


lib.ob_new.restype = ctypes.POINTER(Control)
lib.ob_bytes.restype = lib.ob_pack.restype = ptr
for name, types in {"ob_grow": [ptr, u32], "ob_text": [ptr, ctypes.c_char_p, u32], "ob_pop_unit": [ptr], "ob_clear_units": [ptr],
                    "ob_load": [ctypes.c_char_p, u32, u32], "ob_bytes": [ptr], "ob_pack": [ptr]}.items():
    getattr(lib, name).argtypes = [ctypes.POINTER(Control), *types]


def place(control, at):
    n = at >> 3
    if n < control.near8:
        return control.base + n * 8
    return control.last_base + (n - control.from8) * 8      # one of the pieces between them: a call, not in this trial


def number(name):
    field = getattr(UnitData, name).offset

    def get(self):
        if self.c.read != self.v:
            raise RuntimeError("the message has changed: take the view from root again")
        return i32.from_address(self.p + field).value

    def set(self, value):
        if self.c.read != self.v:
            raise RuntimeError("the message has changed: take the view from root again")
        i32.from_address(self.p + field).value = value
    return property(get, set)


class Unit:
    __slots__ = "c", "p", "v"

    def __init__(self, c, p, v):
        self.c, self.p, self.v = c, p, v

    id, owner, x, y, hp = (number(n) for n in ("id", "owner", "x", "y", "hp"))

    @property
    def name(self):
        p = self.p + 20
        h = Handle.from_address(p)
        if h.at & 2:
            return ctypes.string_at(p + 1, h.at >> 2 & 7).decode()
        return ctypes.string_at(place(self.c, h.at), h.size).decode()

    @name.setter
    def name(self, text):
        data = text.encode()
        lib.ob_text(self.c, self.p + 20, data, len(data))


class Units:
    def __init__(self, c, p, v):
        self.c, self.p, self.v = c, p, v

    def __len__(self):
        return Handle.from_address(self.p).size

    def __getitem__(self, i):
        h = Handle.from_address(self.p)
        if not 0 <= i < h.size:
            raise IndexError(i)
        return Unit(self.c, place(self.c, h.at) + i * 28, self.v)

    def add(self):
        h = Handle.from_address(self.p)
        lib.ob_grow(self.c, self.p, 28)                     # does nothing if there is room
        p = place(self.c, h.at) + h.size * 28
        ctypes.memset(p, 0, 28)
        h.size += 1
        return Unit(self.c, p, self.v)

    def numpy(self):
        import numpy
        h = Handle.from_address(self.p)
        memory = (ctypes.c_char * (h.size * 28)).from_address(place(self.c, h.at))
        return numpy.frombuffer(memory, dtype=numpy.dtype(UnitData))


class Message:
    def __init__(self):
        self.pointer = lib.ob_new()
        self.c = self.pointer.contents

    @property
    def units(self):
        return Units(self.c, self.c.base + 40, self.c.read)

    def load(self, message, checked):
        if not lib.ob_load(self.c, message, len(message), checked):
            raise ValueError("refused")

    def pack(self):
        n = u32()
        return ctypes.string_at(lib.ob_pack(self.c, ctypes.byref(n)), n.value)


def best(work, each=1):
    times = []
    for _ in range(9):
        start = time.perf_counter_ns()
        work()
        times.append(time.perf_counter_ns() - start)
    return min(times) / each


m = Message()
units = m.units
for i in range(1000):
    unit = units.add()
    unit.id, unit.hp = i, 100
    unit.name = f"Archer Captain {i}" if i % 2 else f"u{i}"
wire = m.pack()
m.load(wire, True)
units = m.units
units[3].hp -= 5
units[4].name = "Commander of the North"
assert units[3].hp == 95 and units[4].name == "Commander of the North" and sum(u.hp for u in units) == 99995
print(f"1,000 units, {len(wire)} bytes, ns for each unit")


def rename():
    for u in units:
        u.name = "Renamed Commander of the North"


def heal():
    for u in units:
        u.hp += 1


print(f"  take a unit, read a number          {best(lambda: sum(u.hp for u in units), 1000):8.1f}")
print(f"  take a unit, read its name          {best(lambda: [u.name for u in units], 1000):8.1f}")
print(f"  take a unit, change a number        {best(heal, 1000):8.1f}")
print(f"  take a unit, set its name           {best(rename, 1000):8.1f}")
print(f"  receive all of it, unchecked        {best(lambda: m.load(wire, False), 1000):8.1f}")
units = m.units
try:
    hp = units.numpy()["hp"]
    hp += 1
    assert units[3].hp == 101
    print(f"  NumPy: the sum of a number          {best(lambda: units.numpy()['hp'].sum(), 1000):8.1f}")
    print(f"  NumPy: change a number of all       {best(lambda: units.numpy()['hp'].__iadd__(1), 1000):8.1f}")
except ImportError:
    print("  without NumPy")
plain = [dict(hp=1) for _ in range(1000)]
print(f"  Python alone: read from a dict      {best(lambda: sum(u['hp'] for u in plain), 1000):8.1f}")
