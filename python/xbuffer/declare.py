"""Records, messages and enums: what the generated modules are made of (include/xbuffer/ext/python.hpp)."""
import ctypes
import functools

from ._buffer import Buffer
from ._containers import Array, ArrayType, List, Map, MapType, Vector, short
from ._native import Error, byref, xc_message
from ._types import (CHARACTER, FLOATING, RECORD, SIGNED, UNSIGNED, Boolean, Enumeration, Number, Optional, Spare, Text, Type,
                     View, to_python)

i8, i16, i32, i64 = (Number(SIGNED, code) for code in "bhiq")
u8, u16, u32, u64 = (Number(UNSIGNED, code) for code in "BHIQ")
f32, f64 = (Number(FLOATING, code) for code in "fd")
boolean, char, byte, text = Boolean(), Number(CHARACTER, "B"), Enumeration(u8, {}), Text()
spare = functools.cache(Spare)


def type_of(t):
    """The generated code names a record or an enum by its class."""
    return t if isinstance(t, Type) else t._type


def _made_once(kind):
    # Two fields of one type have to have one Type: their values can be copied to each other.
    made = functools.cache(kind)
    return lambda *arguments: made(*(a if isinstance(a, int) else type_of(a) for a in arguments))


vector, map_of, optional, array = map(_made_once, (Vector, MapType, Optional, ArrayType))


def enum(number):
    """@enum(i32): the numbers of an enum are of this type."""
    def decorate(cls):
        cls._type = Enumeration(number, {int(member): member for member in cls})
        return cls
    return decorate


class at:
    """A field in the class of a record: its offset, its type, and its name in C++ if Python has another use for that."""

    def __init__(self, offset, type, name=None):
        self.offset, self.type, self.name = offset, type_of(type), name


class RecordType(Type):
    def __init__(self, name, size, align, fields, start, before, view):
        # Of each field: the name, the offset, the type.
        self.name, self.view = name, view
        self.fields = [(attribute, field.offset, field.type) for attribute, field in fields if type(field.type) is not Spare]
        self.has_containers, self.has_lists = (any(getattr(t, what) for _, _, t in self.fields)
                                               for what in ("has_containers", "has_lists"))
        self.start = bytes(start.get(i, 0) for i in range(size))
        super().__init__(RECORD, size, align, fields=[(field.name or attribute, field.offset, field.type)
                                                      for attribute, field in fields],
                         before=before and type_of(before), start=self.start if start else None)

    def python(self, c, place, number):
        return {name: t.python(c, place + offset, number) for name, offset, t in self.fields}

    def fill(self, c, place, number, values):
        """From a dict, or from a record of another type with these fields. What it does not name is as C++ starts it."""
        values = to_python(values)
        if not isinstance(values, dict):
            raise TypeError(f"XBuffer: a {self.name} is set from a dict or from another {self.name}, not from "
                            f"{type(values).__name__}")
        unknown = values.keys() - {name for name, _, _ in self.fields}
        if unknown:
            raise KeyError(f"XBuffer: {self.name} has no field {', '.join(sorted(map(str, unknown)))}")
        for name, offset, t in self.fields:
            if name in values:
                t.set(c, place + offset, number, values[name])
            else:
                t.reset(c, place + offset, number, self.start[offset:])

    def reset(self, c, place, number, start):
        for _, offset, t in self.fields:
            t.reset(c, place + offset, number, start[offset:])

    # As the key of a map: a tuple.
    def key(self, value):
        value = to_python(value)
        if isinstance(value, dict) and value.keys() == {name for name, _, _ in self.fields}:
            value = tuple(value[name] for name, _, _ in self.fields)
        if not isinstance(value, tuple) or len(value) != len(self.fields):
            raise TypeError(f"XBuffer: a key of this map is a tuple of {', '.join(name for name, _, _ in self.fields)}")
        return b"".join(t.key(part) for (_, _, t), part in zip(self.fields, value))

    def keys(self, c, place, count):
        return [self.key_at(there) for there in range(place, place + count * self.size, self.size)]

    def key_at(self, place):
        return tuple(t.key_at(place + offset) if type(t) is RecordType else t.many(place + offset, 1)[0]
                     for _, offset, t in self.fields)

    def make_dtype(self):
        seen = [(name, offset, t.dtype()) for name, offset, t in self.fields if not t.has_containers]
        names, offsets, formats = zip(*seen) if seen else ((), (), ())
        return {"names": names, "formats": formats, "offsets": offsets, "itemsize": self.size}


def version(size, align, *fields, before=None):
    """An earlier version of a record. Its fields are in the fingerprint of the later ones, and Python does not use it."""
    return RecordType("", size, align, [(field.name, field) for field in fields], {}, before, None)


class _RecordClass(type(ctypes.Structure)):
    """Turns the fields in the body of a record's class into properties, over parts that read the bytes below."""

    def __new__(meta, name, bases, body, size=None, align=None, start={}, before=None, message=None, fingerprint=None,
                to_players=False):
        if size is None:
            return super().__new__(meta, name, bases, body)
        fields = [(attribute, value) for attribute, value in body.items() if isinstance(value, at)]
        parts, end = [], 0
        for attribute, field in fields:
            if type(field.type) is Spare:
                del body[attribute]
                continue
            body[attribute] = field.type.field(field.offset)
            for part, type_ in field.type.raw(field.offset):
                parts += [(f"__{end}", ctypes.c_uint8 * (field.offset - end))] * (field.offset != end) + [(part, type_)]
                end = field.offset + ctypes.sizeof(type_)
        parts += [(f"__{end}", ctypes.c_uint8 * (size - end))] * (size != end)
        body.update(__slots__=(), _pack_=1, _layout_="ms", _fields_=parts)
        cls = super().__new__(meta, name, bases, body)
        cls._type = RecordType(name, size, align, fields, start, before, cls)
        if message is not None:
            found = ctypes.c_uint64()
            cls._message = xc_message(message.encode(), len(message), cls._type.handle, to_players, byref(found))
            cls._message_name = message
            if found.value != fingerprint:
                raise Error("wrong_type", f"the generated class {name} does not describe its C++ type; generate it again")
        return cls

    def __init__(cls, name, bases, body, **_):
        super().__init__(name, bases, body)

    def __call__(cls, limit=None):
        """An empty message of this type."""
        return Buffer(cls._whole(), limit)

    @property
    def attach(cls):
        """World.attach(address): the message of an XShared<World> in C++, by its address(), or of another buffer in this process.

        It is the same memory, and stays with its owner. After the owner has given it back, everything here raises.
        """
        # A property of the class of the class: so a field with this name cannot hide it.
        return functools.partial(Buffer._attach, cls._whole())

    def _whole(cls):
        if cls._message is None:
            raise TypeError(f"XBuffer: a {cls.__name__} is a part of a message and is made there: list.add(), map.add(key)")
        return cls


class Record(View, metaclass=_RecordClass):
    """A record of a message, where it lies. Its attributes are the fields that it has in C++."""
    __slots__ = ()
    _message = None

    def _show(self):
        return f"{type(self).__name__}({', '.join(f'{name}={short(getattr(self, name))}' for name, _, _ in self._type.fields)})"
