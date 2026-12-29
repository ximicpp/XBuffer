"""The types of a message: how a value lies in memory (docs/FORMAT.md), and what Python makes of it.

Numbers, enums and texts become Python values, an XOptional the value in it or None. All else is a view: an object that lies on
the bytes of the message itself, with its control block and the number that Control.stamp has to be at each access.

No function here may touch memory of a message before it has compared the two numbers: the memory can be gone.
"""
import ctypes
from collections.abc import Iterator
from operator import attrgetter

from ._native import (address_of, byref, content, in_use, look, pointer, u8, u32, u64, xc_clear_elements, xc_copy_value, xc_emplace,
                      xc_reset, xc_set_text, xc_type)

SPARE, UNSIGNED, SIGNED, FLOATING, BOOLEAN, CHARACTER, UNSIGNED_ENUM, SIGNED_ENUM = range(8)    # xbuffer::image::Kind
STRING, VECTOR, MAP, OPTIONAL, RECORD, ARRAY = range(8, 14)


class _XField(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("name_length", u32), ("offset", u32), ("type", pointer)]


class _XDescription(ctypes.Structure):
    _fields_ = [("kind", u32), ("size", u32), ("align", u32), ("count", u32), ("element", pointer), ("value", pointer),
                ("fields", pointer), ("before", pointer), ("start", pointer)]


# ---------------------------------------------------------------- views

class View(ctypes.Structure):
    """What all views have in common. It has no public names, because a record has those of its fields."""
    __slots__ = "_c", "_v"      # the control block, and the number of this view
    __hash__ = None
    _type = None

    def __eq__(self, other):
        return self is other or to_python(self) == to_python(other)

    def __repr__(self):
        try:
            return self._show()
        except ReferenceError:
            return f"<{type(self).__name__} that has ended>"

    def __reduce_ex__(self, protocol):
        raise TypeError("XBuffer: a view cannot be copied without its message; use xbuffer.to_python()")


def to_python(value):
    """The content of a view as Python objects that do not depend on the message: dict, list, str, numbers and enums."""
    if isinstance(value, View):
        c, number, place = value._c, value._v, address_of(value)
        return value._type.python(c, place, number if c.stamp == number else look(c, place, value._type.size, number))
    return value


def plain(value, address):
    """The value without views of the message whose control block is at this address: its memory is about to change."""
    if isinstance(value, View):
        return to_python(value) if value._c.address == address else value
    if isinstance(value, dict):
        return {key: plain(one, address) for key, one in value.items()}
    if isinstance(value, (list, tuple, Iterator)):
        return [plain(one, address) for one in value]
    return value


def view_at(view, c, place, number):
    result = view.from_address(place)
    result._c = c
    result._v = number
    return result


def number_of_new(c, place, size):
    """The number for a view of what has just been made."""
    return c.stamp or look(c, place, size, c.current)


class Type:
    """A type of C++. The functions that get a place and a number have checked them: something of this type is there."""
    view = None             # the class of its views
    code = None             # of a number: the letter that array.array and NumPy have for it
    has_containers = False  # else its bytes are all there is to it
    has_lists = False       # a list or a map is in it, whose elements NumPy can use

    def __init__(self, kind, size, align, count=0, element=None, value=None, fields=(), before=None, start=None):
        self.size, self.align = size, align
        listed = (_XField * len(fields))(*((name.encode(), len(name), at, type_.handle) for name, at, type_ in fields))
        self.handle = xc_type(byref(_XDescription(
            kind, size, align, count or len(fields), element and element.handle, value and value.handle,
            address_of(listed) if fields else None, before and before.handle, start and ctypes.cast(start, pointer))))
        self._dtype = None

    def get(self, c, place, number):
        """The value for Python, or a view of it."""
        return view_at(self.view, c, place, number)

    def put(self, c, place, number, value):
        """Replaces the value: by the content of a view of the same type, or by what fill() makes of Python objects."""
        self.set(c, place, number, value if type(value) is self.view else plain(value, c.address))

    def set(self, c, place, number, value):
        """The same after plain()."""
        if type(value) is not self.view:
            self.fill(c, place, number, value)
            return
        source, there = value._c, address_of(value)
        if source.stamp != value._v:
            look(source, there, self.size, value._v)
        if there != place:
            self.drop(c)
            xc_copy_value(c.address, self.handle, place, source.address, there)

    def drop(self, c):
        """Before a value goes: the memory of its lists is given back with it."""
        if c.loans and self.has_lists:
            raise in_use()

    def field(self, at):
        """The property of a record that has a field of this type at this offset."""
        def get(record):
            return self.get(record._c, address_of(record) + at, record._v)

        def put(record, value):
            c, place, number = record._c, address_of(record) + at, record._v
            self.put(c, place, number if c.stamp == number else look(c, place, self.size, number), value)
        return property(get, put)

    def raw(self, at):
        """The parts that the class of a record needs to have for field()."""
        return []

    def dtype(self):
        """What it is in an array of NumPy. TypeError: it has to be read one by one."""
        if self._dtype is None:
            import numpy
            self._dtype = numpy.dtype(self.make_dtype())
        return self._dtype

    def make_dtype(self):
        raise TypeError("XBuffer: NumPy sees numbers, enums, and records, arrays and optionals of them, but no strings, lists and "
                        "maps")


# ---------------------------------------------------------------- numbers

_NUMBERS = {"b": ctypes.c_int8, "B": u8, "h": ctypes.c_int16, "H": ctypes.c_uint16, "i": ctypes.c_int32, "I": u32,
            "q": ctypes.c_int64, "Q": u64, "f": ctypes.c_float, "d": ctypes.c_double}


class Number(Type):
    from_raw = None             # what Python makes of the number, if it is not the number

    def __init__(self, kind, code):
        self.ctype, self.code = _NUMBERS[code], code
        size = ctypes.sizeof(self.ctype)
        super().__init__(kind, size, size)
        self.low, self.high = (-(1 << 8 * size - 1), (1 << 8 * size - 1) - 1) if code in "bhiq" else (0, (1 << 8 * size) - 1)

    def to_raw(self, value):
        # ctypes would leave out the upper bits of a number that is too large.
        if self.code not in "fd" and not self.low <= value <= self.high:
            raise OverflowError(f"XBuffer: {value} is not in {self.low}..{self.high}")
        return value

    def pack(self, value):
        return bytes(self.ctype(self.to_raw(value)))

    def many(self, place, count):
        """These elements as a list."""
        numbers = (self.ctype * count).from_address(place)[:]
        return numbers if self.from_raw is None else list(map(self.from_raw, numbers))

    def get(self, c, place, number):
        value = self.ctype.from_address(place).value
        return value if self.from_raw is None else self.from_raw(value)
    python = get

    def put(self, c, place, number, value):
        value = self.to_raw(value)
        if c.stamp != number:
            look(c, place, self.size, number)
        self.ctype.from_address(place).value = value
    set = put

    def reset(self, c, place, number, start):
        if c.stamp != number:
            look(c, place, self.size, number)
        ctypes.memmove(place, start, self.size)

    def raw(self, at):
        return [(f"_{at}", self.ctype)]

    def field(self, at):
        name, size, from_raw, to_raw = f"_{at}", self.size, self.from_raw, self.to_raw
        read = attrgetter(name)

        def get(record):
            c = record._c
            if c.stamp != record._v:
                look(c, address_of(record) + at, size, record._v)
            return read(record)

        def get_other(record):
            c = record._c
            if c.stamp != record._v:
                look(c, address_of(record) + at, size, record._v)
            return from_raw(read(record))

        def put(record, value):
            value = to_raw(value)
            c = record._c
            if c.stamp != record._v:
                look(c, address_of(record) + at, size, record._v)
            setattr(record, name, value)
        return property(get if from_raw is None else get_other, put)

    def key(self, value):
        """The bytes of a key in a map."""
        return self.pack(value)

    def keys(self, c, place, count):
        return self.many(place, count)

    def make_dtype(self):
        return "<" + self.code


class Boolean(Number):
    from_raw = staticmethod(bool)

    def __init__(self):
        super().__init__(BOOLEAN, "B")

    def to_raw(self, value):
        return 1 if value else 0

    def make_dtype(self):
        return "?"


class Enumeration(Number):
    def __init__(self, number, members):
        super().__init__(SIGNED_ENUM if number.low else UNSIGNED_ENUM, number.code)
        # A message can also have numbers that are no member. They stay numbers.
        self.from_raw = lambda value: members.get(value, value)


# ---------------------------------------------------------------- texts and optionals

def encode(value):
    """The bytes of a text. Those that are not UTF-8 have the form that Python also gives to such file names."""
    if isinstance(value, str):
        return value.encode("utf-8", "surrogateescape")
    if isinstance(value, (bytes, bytearray, memoryview)):
        return bytes(value)
    raise TypeError(f"XBuffer: a text is str or bytes, not {type(value).__name__}")


class _Characters(dict):
    """char[size], made when it is needed: the fastest way to read some bytes. ctypes.string_at() takes twice as long."""

    def __missing__(self, size):
        self[size] = made = ctypes.c_char * size
        return made


_characters = _Characters()


class Text(Type):
    has_containers = True

    def __init__(self):
        super().__init__(STRING, 8, 4)

    @staticmethod
    def of(c, handle):
        """The text to which these 8 bytes lead."""
        if handle & 2:      # up to 7 bytes lie in the handle itself
            return handle.to_bytes(8, "little")[1:1 + (handle >> 2 & 63)].decode("utf-8", "surrogateescape")
        if not handle:
            return ""
        size, at = handle >> 32, handle & 0xffffffff
        place = c.first + (at & ~7) if at >> 3 < c.first_units else content(c, at)
        text = _characters[size].from_address(place).raw if size < 256 else ctypes.string_at(place, size)
        return text.decode("utf-8", "surrogateescape")

    def get(self, c, place, number):
        return self.of(c, u64.from_address(place).value)
    python = get

    def put(self, c, place, number, value):
        value = encode(value)
        xc_set_text(c.address, place, value, len(value))
    set = put

    def reset(self, c, place, number, start):
        xc_clear_elements(c.address, self.handle, place)

    def raw(self, at):
        return [(f"_{at}", u64)]

    def field(self, at):
        read, of = attrgetter(f"_{at}"), self.of

        def get(record):
            c = record._c
            if c.stamp != record._v:
                look(c, address_of(record) + at, 8, record._v)
            return of(c, read(record))
        return property(get, super().field(at).fset)

    key = staticmethod(encode)

    def keys(self, c, place, count):
        return [self.of(c, handle) for handle in (u64 * count).from_address(place)]


class Optional(Type):
    """The value, one byte that says whether there is one, and zeros."""

    def __init__(self, element):
        self.element, self.view = element, element.view
        self.has_containers, self.has_lists = element.has_containers, element.has_lists
        super().__init__(OPTIONAL, element.size + element.align, element.align, element=element)

    def has(self, place):
        return u8.from_address(place + self.element.size).value != 0

    def get(self, c, place, number):
        return self.element.get(c, place, number) if self.has(place) else None

    def python(self, c, place, number):
        return self.element.python(c, place, number) if self.has(place) else None

    def set(self, c, place, number, value):
        if value is None:
            self.reset(c, place, number, None)
            return
        if type(value) is self.view and address_of(value) == place:
            return              # the value itself, which xc_emplace() would give up
        if self.element.code:
            value = self.element.to_raw(value)
        elif type(self.element) is Text:
            value = encode(value)
        self.drop(c)
        there = xc_emplace(c.address, self.handle, place)
        self.element.set(c, there, number_of_new(c, there, self.element.size), value)

    def reset(self, c, place, number, start):
        self.drop(c)
        xc_reset(c.address, self.handle, place)

    def field(self, at):
        def get(record):
            c, place, number = record._c, address_of(record) + at, record._v
            return self.get(c, place, number if c.stamp == number else look(c, place, self.size, number))
        return property(get, super().field(at).fset)

    def make_dtype(self):
        return {"names": ["value", "has"], "formats": [self.element.dtype(), "?"], "offsets": [0, self.element.size],
                "itemsize": self.size}


class Spare(Type):
    """Bytes that are kept for fields of later versions. Nobody sees them."""

    def __init__(self, size):
        super().__init__(SPARE, size, 1)
