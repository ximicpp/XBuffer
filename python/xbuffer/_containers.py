"""Lists, maps and arrays of a message."""
import array
import collections.abc
import ctypes
import functools
import types
from operator import index as to_index

from ._native import (address_of, byref, content, count_for, in_use, lend, look, u32, up8, xc_assign, xc_clear_elements,
                      xc_erase, xc_erase_entry, xc_erase_marked, xc_find, xc_insert, xc_insert_entry, xc_insert_text, xc_push,
                      xc_reserve_elements, xc_resize, xc_shape, xc_value)
from ._types import ARRAY, MAP, VECTOR, Text, Type, View, encode, number_of_new, plain, to_python, view_at

_missing = object()


def _first(items, count, end=""):
    """A short text for repr()."""
    shown = [f"{key!r}: {short(value)}" if key is not _missing else short(value) for key, value in items]
    return ", ".join(shown + ([f"... {count - len(shown)} more"] if count > len(shown) else []))


def short(value):
    return f"<{len(value)}>" if isinstance(value, (Container, Array)) else repr(value)


def _to_numpy(c, element, place, count, number):
    import numpy
    dtype = element.dtype()
    if not count:
        return numpy.empty(0, dtype)
    size = count * element.size
    if c.stamp != number:
        look(c, place, size, number)
    result = numpy.ndarray(count, dtype, lend(c, c.loans, place, size))
    return _records_class().of(result) if element.has_containers else result


@functools.cache
def _records_class():
    import numpy

    class Records(numpy.ndarray):
        """Records with strings, lists or maps, which NumPy does not see. If it copied such a record into another, as sort()
        does, two would share them. So the array cannot be written to, but each of its fields can."""
        fields = None           # the same as an array that can be written to

        @classmethod
        def of(cls, fields):
            result = fields.view(cls)
            result.fields = fields
            result.flags.writeable = False
            return result

        def __getitem__(self, key):
            if self.fields is None:
                return super().__getitem__(key)
            part = self.fields[key]
            return self.of(part) if isinstance(part, numpy.ndarray) and not isinstance(key, str) else part

        def __setitem__(self, key, value):
            if self.fields is None or not isinstance(key, str):
                raise TypeError("XBuffer: NumPy cannot copy a record with strings, lists or maps; set its fields, as in "
                                "array['hp'][3] = 5, or use the list itself")
            self.fields[key] = value
    return Records


class Container(View):
    """A string, a list or a map lies in its record as a handle: where its content starts, and how many elements it has."""
    __slots__ = ()
    _fields_ = [("_at", u32), ("_size", u32)]
    __class_getitem__ = classmethod(types.GenericAlias)

    def _open(self):
        """Control block, address of the handle, and the number for views of what is in it."""
        c, place, number = self._c, address_of(self), self._v
        return c, place, number if c.stamp == number else look(c, place, 8, number)

    def _change(self, drops=False):
        """The same, before elements come, or go: `drops`."""
        c, place, number = self._open()
        if c.loans and self._size:
            held = self._type.held
            if drops:
                held.drop(c)
            block, places = self._entries(c)
            if any(block <= loan < max(places) + held.size for loan in c.loans):
                raise in_use()
        return c, place, number

    def __len__(self):
        self._open()
        return self._size

    def clear(self):
        c, place, _ = self._change(drops=True)
        xc_clear_elements(c.address, self._type.handle, place)

    def reserve(self, count):
        """Makes room for `count` elements in all, so that adding them moves nothing."""
        count = count_for(count, self._type.held.size)
        c, place, _ = self._change()
        xc_reserve_elements(c.address, self._type.handle, place, count)


# ---------------------------------------------------------------- lists

class List(Container):
    """An XVector. It works like a Python list; a view of an element ends when elements in front of it come or go, or when the list
    has to grow."""
    __slots__ = ()

    # Made for each type: it is what programs do most.
    @staticmethod
    def _getter(element):
        stride, view, get = element.size, element.view, element.get
        gives_views = type(element).get is Type.get

        def __getitem__(self, index):
            c, number = self._c, self._v
            if c.stamp != number:
                number = look(c, address_of(self), 8, number)
            size = self._size
            if type(index) is not int:
                if isinstance(index, slice):
                    return [self[i] for i in range(*index.indices(size))]
                index = to_index(index)
            if index < 0:
                index += size
            if not 0 <= index < size:
                raise IndexError("XBuffer: list index out of range")
            at = self._at
            place = (c.first + (at & ~7) if at < c.first_bytes else content(c, at)) + index * stride
            if not gives_views:
                return get(c, place, number)
            result = view.from_address(place)
            result._c = c
            result._v = number
            return result
        return __getitem__

    def __setitem__(self, index, value):
        c, _, number = self._open()
        place, element = self._place(c, index), self._type.element
        element.put(c, place, number if c.stamp == number else look(c, place, element.size, number), value)

    def _entries(self, c):
        """The address of the block, and those of all elements."""
        size, stride = self._size, self._type.element.size
        first = content(c, self._at) if size else 0
        return first, range(first, first + size * stride, stride)

    def _place(self, c, index):
        size, index = self._size, to_index(index)
        if index < 0:
            index += size
        if not 0 <= index < size:
            raise IndexError("XBuffer: list index out of range")
        return content(c, self._at) + index * self._type.element.size

    def __delitem__(self, index):
        c, place, _ = self._change(drops=True)
        size = self._size
        gone = range(*index.indices(size)) if isinstance(index, slice) else None
        if gone is None:
            index = range(size)[index]
            xc_erase(c.address, self._type.handle, place, index, 1)
        elif gone.step == 1 and gone:
            xc_erase(c.address, self._type.handle, place, gone.start, len(gone))
        elif gone:
            marks = bytearray(size // 64 * 8 + 8)
            for i in gone:
                marks[i >> 3] |= 1 << (i & 7)
            xc_erase_marked(c.address, self._type.handle, place, bytes(marks))

    def __iter__(self):
        c, _, _ = self._open()
        size, element = self._size, self._type.element
        first, places = self._entries(c)
        if element.code:
            return iter(element.many(first, size) if size else ())
        return self._walk(c, element, self._at, size, places, c.last)

    def _walk(self, c, element, at, size, places, last):
        # The list has changed if its handle has. A large one can also get other memory and keep it: the last piece has moved then.
        for place in places:
            _, _, number = self._open()
            if self._size != size or self._at != at or c.last != last and content(c, at) != places.start:
                raise RuntimeError("XBuffer: the list has changed in the loop; take the elements to remove with remove_if()")
            yield element.get(c, place, number)

    def add(self):
        """Adds an element that is as C++ starts it, and returns it."""
        c, place, _ = self._change()
        element = self._type.element
        there = xc_push(c.address, self._type.handle, place, None)
        return element.get(c, there, number_of_new(c, there, element.size))

    def append(self, value):
        element = self._type.element
        if element.code:
            value = element.pack(value)
            c, place, _ = self._change()
            xc_push(c.address, self._type.handle, place, value)
        else:
            self._insert(None, value)

    def insert(self, index, value):
        """Puts the value in front of the element at `index`."""
        self._insert(to_index(index), value)

    def _insert(self, index, value):
        element, handle = self._type.element, self._type.handle
        if element.code:
            value = element.pack(value)
        elif type(element) is Text:
            value = encode(value)
        elif type(value) is not element.view:
            value = plain(value, self._c.address)
        c, place, _ = self._change()
        size = self._size
        index = size if index is None else max(index + size, 0) if index < 0 else min(index, size)
        if element.code:
            xc_insert(c.address, handle, place, index, 1, value)
            return
        if type(element) is Text:
            xc_insert_text(c.address, place, index, value, len(value))
            return
        inside = -1             # which of our own elements the value is: it can move now
        if type(value) is element.view and value._c.address == c.address and size:
            if c.stamp != value._v:
                look(c, address_of(value), element.size, value._v)
            inside = (address_of(value) - content(c, self._at)) // element.size
        there = xc_push(c.address, handle, place, None) if index == size else xc_insert(c.address, handle, place, index, 1, None)
        try:
            number = number_of_new(c, there, element.size)
            if 0 <= inside < size:
                value = view_at(element.view, c, there + (inside + (inside >= index) - index) * element.size, number)
            element.set(c, there, number, value)
        except BaseException:
            xc_erase(c.address, handle, place, index, 1)
            raise

    def extend(self, values):
        """Adds these values at the end."""
        element = self._type.element
        if element.code:
            values = self._numbers(values)
            c, place, _ = self._change()
            if values:
                xc_insert(c.address, self._type.handle, place, self._size, len(values), values.buffer_info()[0])
            return
        for value in plain(iter(values), self._c.address):
            self.append(value)

    def __iadd__(self, values):
        self.extend(values)
        return self

    def _numbers(self, values):
        element = self._type.element
        if element.from_raw is not None:
            values = map(element.to_raw, values)
        return array.array(element.code, values)

    def pop(self, index=-1):
        """Removes an element and returns it, as Python objects."""
        value = to_python(self[index])
        del self[index]
        return value

    def remove_if(self, condition):
        """Removes the elements for which condition(element) is true, and returns how many."""
        size = len(self)
        marks, count = bytearray(size // 64 * 8 + 8), 0
        for i, element in enumerate(self):
            if condition(element):
                marks[i >> 3] |= 1 << (i & 7)
                count += 1
        c, place, _ = self._change(drops=True)
        if self._size != size:
            raise RuntimeError("XBuffer: the function that remove_if() asks has changed the list")
        if count:
            xc_erase_marked(c.address, self._type.handle, place, bytes(marks))
        return count

    def resize(self, count):
        """New elements are as C++ starts them."""
        count = count_for(count, self._type.element.size)
        c, place, _ = self._change(drops=count < self._size)
        xc_resize(c.address, self._type.handle, place, count)

    def numpy(self):
        """The elements in an array of NumPy, without a copy: what is written to one is in the other.

        Records become named fields: units.numpy()["hp"] += 1. Strings, lists and maps in them are left out. As long as the array
        or a part of it is alive, this list cannot get or lose elements, and the message cannot be sent or received into.
        """
        c, _, number = self._open()
        place = content(c, self._at) if self._size else 0
        return _to_numpy(c, self._type.element, place, self._size, number)

    __contains__ = collections.abc.Sequence.__contains__
    __reversed__ = collections.abc.Sequence.__reversed__
    index = collections.abc.Sequence.index
    count = collections.abc.Sequence.count
    remove = collections.abc.MutableSequence.remove

    def _show(self):
        return f"[{_first(((_missing, self[i]) for i in range(min(len(self), 5))), len(self))}]"


collections.abc.Sequence.register(List)


class Vector(Type):
    has_containers = has_lists = True

    def __init__(self, element):
        self.element = self.held = element
        super().__init__(VECTOR, 8, 4, element=element)
        self.view = type("List", (List,), {"__slots__": (), "_type": self, "__getitem__": List._getter(element)})

    def python(self, c, place, number):
        here = view_at(self.view, c, place, number)
        return list(here) if self.element.code else [self.element.python(c, there, number) for there in here._entries(c)[1]]

    def fill(self, c, place, number, values):
        here = view_at(self.view, c, place, number)
        if self.element.code:
            values = here._numbers(values)
            here._change()
            xc_assign(c.address, self.handle, place, values.buffer_info()[0], len(values))
            return
        values = plain(iter(values), c.address)
        here.clear()
        for value in values:
            here.append(value)

    def reset(self, c, place, number, start):
        view_at(self.view, c, place, number).clear()


# ---------------------------------------------------------------- maps

class Map(Container):
    """An XMap: like a dict, in the order of its keys. Keys are numbers, enums, str, or tuples for records."""
    __slots__ = ()

    def _find(self, key):
        """Control block, number, and the address of the value or None."""
        c, place, number = self._open()
        key = self._type.key.key(key)
        return c, number, xc_find(c.address, self._type.handle, place, key, len(key), byref(u32()))

    def __getitem__(self, key):
        c, number, there = self._find(key)
        if there is None:
            raise KeyError(key)
        return self._type.value.get(c, there, number)

    def get(self, key, default=None):
        c, number, there = self._find(key)
        return default if there is None else self._type.value.get(c, there, number)

    def __contains__(self, key):
        return self._find(key)[2] is not None

    def add(self, key):
        """The value of this key. A new one is as C++ starts it."""
        c, number, there = self._find(key)
        if there is None:
            there, number = self._insert(key)[:2]
        return self._type.value.get(c, there, number)

    def __setitem__(self, key, value):
        t = self._type.value
        if t.code:
            value = t.to_raw(value)
        elif type(value) is not t.view:
            value = plain(value, self._c.address)
        c, number, there = self._find(key)
        if there is not None:
            t.set(c, there, number, value)
            return
        there, number, index, moved = self._insert(key, value if type(value) is t.view else None)
        try:
            t.set(c, there, number, value if moved is None else moved)
        except BaseException:
            xc_erase_entry(c.address, self._type.handle, address_of(self), index)
            raise

    def _insert(self, key, value=None):
        """Address, number and index of a new value, and `value` where it is now if it is one of ours."""
        c, place, _ = self._change()
        handle, t, inside = self._type.handle, self._type.value, None
        if value is not None and value._c.address == c.address:
            if c.stamp != value._v:
                look(c, address_of(value), t.size, value._v)
            places = self._entries(c)[1]
            inside = places.index(address_of(value)) if address_of(value) in places else None
        key, index = self._type.key.key(key), u32()
        xc_find(c.address, handle, place, key, len(key), byref(index))
        there = xc_insert_entry(c.address, handle, place, index, key, len(key))
        number = number_of_new(c, there, t.size)
        if inside is not None:
            value = view_at(t.view, c, xc_value(c.address, handle, place, inside + (inside >= index.value)), number)
        return there, number, index.value, value if inside is not None else None

    def _entries(self, c):
        """The address of the keys, and those of all values. docs/FORMAT.md, "Maps"."""
        size, at = self._size, self._at
        if not size:
            return 0, range(0)
        t = self._type
        keys, capacity, free = content(c, at), size, 0
        if not at & 1:
            capacity, free = (u32 * 2).from_address(keys - 8)
        values = keys + up8(capacity * t.key.size)
        if t.stays and not at & 1:
            places = values
            values += up8(capacity * 4)
            if free:
                return keys, [values + place for place in (u32 * size).from_address(places)]
        return keys, range(values, values + size * t.value.size, t.value.size)

    def __delitem__(self, key):
        c, place, _ = self._change(drops=True)
        data, index = self._type.key.key(key), u32()
        if xc_find(c.address, self._type.handle, place, data, len(data), byref(index)) is None:
            raise KeyError(key)
        xc_erase_entry(c.address, self._type.handle, place, index)

    def pop(self, key, default=_missing):
        """Removes a key and returns its value, as Python objects."""
        value = self.get(key, _missing)
        if value is _missing:
            if default is _missing:
                raise KeyError(key)
            return default
        value = to_python(value)
        del self[key]
        return value

    def keys(self):
        """All keys, in a list."""
        c, _, _ = self._open()
        return self._type.key.keys(c, self._entries(c)[0], self._size) if self._size else []

    def __iter__(self):
        return iter(self.keys())

    def values(self):
        c, _, _ = self._open()
        t, size, at = self._type.value, self._size, self._at
        last, (keys, places) = c.last, self._entries(c)
        # As in List._walk(). And the values lie behind room for keys, so they move when the block gets larger where it is.
        room = u32.from_address(keys - 8) if size and not at & 1 else u32()
        capacity = room.value
        for place in places:
            _, _, number = self._open()
            if (self._size != size or self._at != at or c.last != last and content(c, at) != keys
                    or room.value != capacity):
                raise RuntimeError("XBuffer: the map has changed in the loop; loop over list(map) to change it")
            yield t.get(c, place, number)

    def items(self):
        return zip(self.keys(), self.values())

    update = collections.abc.MutableMapping.update

    def numpy(self):
        """Keys and values in two arrays of NumPy, without a copy: keys, values = stock.numpy(). See List.numpy().

        The keys cannot be written to; texts are a list of str. Only for values of up to 32 bytes without strings, lists and maps:
        others do not lie in the order of the keys.
        """
        t = self._type
        if t.stays:
            raise TypeError("XBuffer: the values of this map do not lie in the order of its keys; use values()")
        c, _, number = self._open()
        size = self._size
        keys, places = self._entries(c)
        values = _to_numpy(c, t.value, places[0] if size else 0, size, number)
        if type(t.key) is Text:
            return self.keys(), values
        names = _to_numpy(c, t.key, keys, size, number)
        names.flags.writeable = False
        return names, values

    def _show(self):
        return f"{{{_first(((key, self[key]) for key in self.keys()[:5]), len(self))}}}"


collections.abc.Mapping.register(Map)


class _XShape(ctypes.Structure):
    _fields_ = [("key", u32), ("value", u32), ("stays", u32)]


class MapType(Type):
    has_containers = has_lists = True

    def __init__(self, key, value):
        self.key, self.value, self.held = key, value, value
        super().__init__(MAP, 8, 4, element=key, value=value)
        shape = _XShape()
        xc_shape(self.handle, byref(shape))
        self.stays = shape.stays != 0       # a value does not move when keys come and go
        self.view = type("Map", (Map,), {"__slots__": (), "_type": self})

    def python(self, c, place, number):
        here = view_at(self.view, c, place, number)
        return dict(zip(here.keys(), [self.value.python(c, there, number) for there in here._entries(c)[1]]))

    def fill(self, c, place, number, values):
        values = plain(dict(values), c.address)
        here = view_at(self.view, c, place, number)
        here.clear()
        here.update(values)

    def reset(self, c, place, number, start):
        view_at(self.view, c, place, number).clear()


# ---------------------------------------------------------------- arrays

class Array(View):
    """A std::array: a list of fixed length."""
    __slots__ = ()
    _fields_ = []
    __class_getitem__ = classmethod(types.GenericAlias)

    def __len__(self):
        return self._type.count

    def _place(self, index):
        index, count = to_index(index), self._type.count
        if index < 0:
            index += count
        if not 0 <= index < count:
            raise IndexError("XBuffer: array index out of range")
        size = self._type.element.size
        c, place, number = self._c, address_of(self) + index * size, self._v
        return c, place, number if c.stamp == number else look(c, place, size, number)

    def __getitem__(self, index):
        if isinstance(index, slice):
            return [self[i] for i in range(*index.indices(self._type.count))]
        return self._type.element.get(*self._place(index))

    def __setitem__(self, index, value):
        self._type.element.put(*self._place(index), value)

    def numpy(self):
        """See List.numpy()."""
        place = address_of(self)
        return _to_numpy(self._c, self._type.element, place, self._type.count, self._v)

    __iter__ = collections.abc.Sequence.__iter__
    __contains__ = collections.abc.Sequence.__contains__
    __reversed__ = collections.abc.Sequence.__reversed__
    index = collections.abc.Sequence.index
    count = collections.abc.Sequence.count

    def _show(self):
        return f"[{_first(((_missing, value) for value in self[:16]), len(self))}]"


collections.abc.Sequence.register(Array)


class ArrayType(Type):
    def __init__(self, element, count):
        self.element, self.count = element, count
        self.has_containers, self.has_lists = element.has_containers, element.has_lists
        super().__init__(ARRAY, count * element.size, element.align, count, element)
        self.view = type("Array", (Array,), {"__slots__": (), "_type": self})

    def places(self, place):
        return range(place, place + self.size, self.element.size)

    def python(self, c, place, number):
        return [self.element.python(c, there, number) for there in self.places(place)]

    def fill(self, c, place, number, values):
        values = plain(iter(values), c.address)
        if len(values) != self.count:
            raise ValueError(f"XBuffer: this array has {self.count} elements, not {len(values)}")
        for there, value in zip(self.places(place), values):
            self.element.set(c, there, number, value)

    def reset(self, c, place, number, start):
        for i, there in enumerate(self.places(place)):
            self.element.reset(c, there, number, start[i * self.element.size:])

    def make_dtype(self):
        return self.element.dtype(), (self.count,)
