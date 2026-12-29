"""The C++ side of the tests: csharp/tests/native/peer.cpp, an XBuffer<Kitchen> behind a small C interface."""
import ctypes
import os
import sys

import xbuffer

import kitchen

names = {"win32": "xbuffer_peer.dll", "darwin": "libxbuffer_peer.dylib"}
_library = ctypes.PyDLL(os.path.join(os.path.dirname(os.path.abspath(os.environ["XBUFFER_CORE"])),
                                     names.get(sys.platform, "libxbuffer_peer.so")))
i32, pointer = ctypes.c_int32, ctypes.c_void_p


def _function(name, result, *arguments):
    function = getattr(_library, name)
    function.restype, function.argtypes = result, arguments
    return function


_new = _function("peer_new", pointer, ctypes.c_uint32)
_from = _function("peer_from", pointer, pointer)
_free = _function("peer_free", None, pointer)
_address = _function("peer_address", pointer, pointer)
_change = _function("peer_change", None, pointer, pointer, i32, ctypes.c_char_p)
_borrow = _function("peer_borrow", pointer, pointer, pointer, pointer)
_pack = _function("peer_pack", pointer, pointer, pointer, pointer)
_start_ledger = _function("peer_start_ledger", None, pointer, i32)
_digest = _function("peer_digest", ctypes.c_uint64, pointer, i32)
_load = _function("peer_load", i32, pointer, i32, i32, ctypes.c_char_p, i32)
_hello = _function("peer_hello", i32, pointer, i32)
_check_hello = _function("peer_check_hello", i32, ctypes.c_char_p, i32)
_error_name = _function("peer_error_name", ctypes.c_char_p, i32)


def error_name(code):
    name = _error_name(code)
    return name and name.decode()


class Peer:
    """With an address: on the message of a buffer in Python. Else on one that C++ owns."""

    def __init__(self, limit=2 ** 31 - 8, address=None):
        self.p = _new(limit) if address is None else _from(address)
        if not self.p:
            raise ValueError("C++ does not take this message")
        self.error = None       # of the last borrow() or pack()

    def __del__(self):
        if self.p:
            _free(self.p)
            self.p = None
    close = __del__

    @property
    def address(self):
        return _address(self.p)

    def change(self, changes):
        """A list of (op, i, j, v, text)."""
        numbers = [number for *four, text in changes for number in (*four, len(text))]
        _change(self.p, (i32 * len(numbers))(*numbers), len(changes), b"".join(change[4] for change in changes))

    def _bytes(self, function):
        size, error = i32(), i32()
        data = function(self.p, ctypes.byref(size), ctypes.byref(error))
        self.error = error_name(error.value)
        return ctypes.string_at(data, size.value)

    def borrow(self):
        return self._bytes(_borrow)

    def pack(self):
        return self._bytes(_pack)

    def digest(self):
        return _digest(self.p, 0)

    def load(self, message, trusted=False, in_place=False):
        """The name of the XErrc."""
        return error_name(_load(self.p, trusted, in_place, bytes(message), len(message)))


def same_ledgers(checked, *addresses):
    """For messages whose images are compared: if one has a ledger (docs/DESIGN.md, "Mistakes"), all get one."""
    for address in addresses:
        _start_ledger(address, checked)


def hello():
    """Of a program that knows Kitchen, the first version of Profile and WorldView."""
    result = ctypes.create_string_buffer(_hello(None, 0))
    _hello(result, len(result))
    return result.raw


def check_hello(message):
    return error_name(_check_hello(message, len(message)))


# ---------------------------------------------------------------- the content as one number: Digest of peer.cpp

_PRIME, _BITS = 0x100_0000_01b3, 2 ** 64 - 1
_PRIME_8 = pow(_PRIME, 8, 2 ** 64)


def digest(root):
    """Goes through the views, or through what to_python() makes of them."""
    result = 0xcbf2_9ce4_8422_2325

    def number(value):
        nonlocal result
        value &= _BITS
        if value < 256:
            result = (result ^ value) * _PRIME_8 & _BITS
        else:
            for byte in value.to_bytes(8, "little"):
                result = (result ^ byte) * _PRIME & _BITS

    def add(t, value):
        nonlocal result
        kind = type(t).__name__
        if kind == "RecordType":
            for name, _, inner in t.fields:
                add(inner, value[name] if type(value) is dict else getattr(value, name))
        elif kind == "Text":
            assert type(value) is str
            value = value.encode("utf-8", "surrogateescape")
            number(len(value))
            for byte in value:
                result = (result ^ byte) * _PRIME & _BITS
        elif kind == "Optional":
            number(value is not None)
            if value is not None:
                add(t.element, value)
        elif kind == "MapType":
            number(len(value))
            for key, content in value.items():
                if type(key) is tuple:
                    for (_, _, inner), part in zip(t.key.fields, key):
                        add(inner, part)
                else:
                    add(t.key, key)
                add(t.value, content)
        elif kind in ("Vector", "ArrayType"):
            if kind == "Vector":
                number(len(value))
            for element in value:
                add(t.element, element)
        elif t.code in "fd":
            assert type(value) is float
            number(int.from_bytes(t.pack(value), "little"))
        else:
            assert type(value) is bool if kind == "Boolean" else isinstance(value, int)
            number(value)
    add(kitchen.Kitchen._type, root)
    return result


# ---------------------------------------------------------------- both on one message

def shared(limit=2 ** 31 - 8, owner="python"):
    """A buffer and a Peer that work on the same message, which belongs to this one of them."""
    if owner == "python":
        mine = kitchen.Kitchen(limit)
        return mine, Peer(address=mine.address)
    cpp = Peer(limit)
    return kitchen.Kitchen.attach(cpp.address), cpp


error = xbuffer.Error
