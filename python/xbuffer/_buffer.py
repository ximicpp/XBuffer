"""Messages as a whole: making, sending, receiving."""
import ctypes
import sys

from ._native import (EMPTY, GONE, HELD, MOST_BYTES, OK, OVER_LIMIT, UNTOUCHED, Error, OverLimit, address_of, byref, control_at,
                      failed, in_use, lend, new_control, pointer, size_for, u8, u32, xc_attach, xc_borrow, xc_check_hello,
                      xc_clear, xc_commit, xc_copy, xc_hello, xc_load, xc_memory, xc_pack_into, xc_prepare, xc_reserve,
                      xc_set_limit, xc_size, xc_take_memory, xc_tidy)
from ._types import view_at

_HEADER = 32            # the bytes in front of the root
_checks = sys.flags.dev_mode


def enable_checks(on=True):
    """To find mistakes while a program is developed, also those of C++ on the same message: a view whose element was removed or
    moved then raises, instead of showing what lies there now. It counts for messages that are made or attached afterwards, and is
    on with python -X dev. It is slow."""
    global _checks
    _checks = on


def _done(code):
    if code != OK:
        raise failed(code)


def _source(message):
    """Something that ctypes passes as the address of these bytes."""
    if isinstance(message, bytes):
        return message, len(message)
    with memoryview(message) as given:
        size = given.nbytes
        if given.readonly or not given.contiguous or size == 0:
            return bytes(given), size
        return byref((u8 * 0).from_buffer(message)), size


class Buffer:
    """A message, which the program reads and changes through `root` and sends without a serialization step. In C++ it is an
    XBuffer<T>, and both languages can work on one message: `address` and T.attach().

    All views and what borrow() gave end with borrow(), tidy(), load(), prepare(), commit(), clear(), reserve(), copy_from() and
    close(), and views of elements when their list or map changes in front of them. One that has ended raises. These calls raise
    BufferError as long as an array of NumPy uses the memory.

    One thread at a time may change a message; while nobody does, any number may read it. The memory is given back by close(), at
    the end of a `with`, or when the message, its views and its arrays are gone.
    """
    __slots__ = "_c", "_kind", "_limit", "_borrowed", "_incoming", "_room", "__weakref__"

    def __init__(self, kind, limit=None):
        limit = MOST_BYTES if limit is None else size_for(limit)
        self._start(kind, new_control(kind._message, limit, _checks), limit)

    @classmethod
    def _attach(cls, kind, address):
        if not address:
            raise ValueError("XBuffer: attach() needs the address of a message")
        _done(xc_attach(address, kind._message))
        buffer = cls.__new__(cls)
        buffer._start(kind, control_at(address, True, _checks), MOST_BYTES)
        return buffer

    def _start(self, kind, control, limit):
        self._kind, self._c = kind, control
        self._limit = limit
        self._borrowed = self._incoming = self._room = None

    def _live(self):
        c = self._c
        if c is None or c.enter == GONE:
            raise ValueError("XBuffer: this message is closed, or its owner in C++ has given it back")
        return c

    def _ending(self):
        """For the calls that end all views."""
        c = self._live()
        if self._borrowed is not None:
            _release(self._borrowed)
            self._borrowed = None
        if c.loans or c.borrowed:
            raise in_use()
        return c

    @property
    def root(self):
        """The content, to be read and changed. Assigning a dict or the root of another message replaces all of it."""
        c = self._c
        if c is None or c.enter:
            c = self._live()
            if c.enter == EMPTY:
                _done(xc_take_memory(c.address))
            elif c.enter == UNTOUCHED:
                c.enter = 0
        return view_at(self._kind, c, c.first + _HEADER, c.current)

    @root.setter
    def root(self, value):
        root = self.root
        root._type.put(root._c, address_of(root), root._v, value)

    @property
    def address(self):
        """For XBuffer<T>::from() in C++. Valid until close()."""
        return self._live().address

    # ---- sending

    def borrow(self):
        """The message as it lies in memory, as a memoryview: without a copy, for receivers that trust this program. It is valid
        until the next change of the message."""
        c = self._ending()
        start, size = pointer(), u32()
        code = xc_borrow(c.address, byref(start), byref(size))
        if code not in (OK, OVER_LIMIT):
            raise failed(code)
        self._borrowed = memoryview(lend(c, c.borrowed, start.value, size.value)).cast("B").toreadonly()
        if code == OVER_LIMIT:
            raise OverLimit(self._borrowed)
        return self._borrowed

    def pack(self):
        """The compact form, as bytes: the smallest, for storage and for receivers that do not trust this program."""
        c = self._live()
        size = u32(xc_size(c.address) + 32)
        message = bytearray(size.value)
        code = xc_pack_into(c.address, byref((u8 * 0).from_buffer(message)), byref(size))
        if code not in (OK, OVER_LIMIT):
            raise failed(code)
        with memoryview(message) as all_of_it:
            message = bytes(all_of_it[:size.value])
        if code == OVER_LIMIT:
            raise OverLimit(message)
        return message

    def tidy(self):
        """Takes back what the message has given up. borrow() does this too; a program that only packs calls it after each round
        of changes."""
        code = xc_tidy(self._ending().address)
        if code != OVER_LIMIT:
            _done(code)

    # ---- receiving. A message that is refused raises Error and changes nothing.

    def load(self, message, *, trusted=False, limit=None):
        """Takes a message from bytes, bytearray or a memoryview. Unless it is trusted, every byte is checked, and only what pack()
        writes is taken. `limit`: the largest one that is taken; without it that of this buffer."""
        source, size = _source(message)
        limit = self._limit if limit is None else size_for(limit)
        _done(xc_load(self._ending().address, source, size_for(size), not trusted, limit))

    def prepare(self, size, *, limit=None):
        """Receiving without a copy: read the message from the network into the memoryview that this returns, then call commit().
        Until then the buffer is empty."""
        wanted, limit = size_for(size), self._limit if limit is None else size_for(limit)
        c = self._ending()
        if self._incoming is None:
            self._incoming = new_control(self._kind._message, MOST_BYTES)
        self._end_room()
        place = pointer()
        _done(xc_prepare(self._incoming.address, c.address, wanted, limit, byref(place)))
        self._room = memoryview(lend(self._incoming, self._incoming.borrowed, place.value, wanted)).cast("B")
        return self._room

    def commit(self, size=None, *, trusted=False, limit=None):
        """Takes the first `size` bytes of what prepare() gave as the message, or all of them. If it is refused, they are gone."""
        if self._room is None:
            raise ValueError("XBuffer: commit() without prepare()")
        size = self._room.nbytes if size is None else size_for(size)
        limit = self._limit if limit is None else size_for(limit)
        c = self._ending()
        self._end_room()
        _done(xc_commit(self._incoming.address, c.address, size, not trusted, limit))

    def _end_room(self):
        if self._room is not None:
            _release(self._room)
            self._room = None
        if self._incoming.borrowed:
            raise in_use()

    # ---- the whole content

    def clear(self):
        """The content of a new message. The memory stays."""
        _done(xc_clear(self._ending().address))

    def copy_from(self, other):
        if other._kind is not self._kind:
            raise TypeError("XBuffer: copy_from() needs a message of the same type")
        _done(xc_copy(self._ending().address, other._live().address))

    def reserve(self, size):
        """Room for a message of this size in bytes."""
        size = size_for(size)
        _done(xc_reserve(self._ending().address, size))

    def set_limit(self, limit):
        """It counts when the message is sent, and for what is received."""
        limit = size_for(limit)
        xc_set_limit(self._live().address, limit)
        self._limit = limit

    def size_bytes(self):
        """Of the message so far, with what it has given up."""
        return xc_size(self._live().address)

    def memory_bytes(self):
        return xc_memory(self._live().address)

    def close(self):
        """Gives the message back, or leaves one of C++ to its owner. Views of it raise from now on."""
        if self._c is not None:
            if self._c.enter != GONE:
                if self._c.enter == HELD:
                    raise failed(3)
                self._ending()
            self._c.__del__()
            self._c = self._incoming = self._room = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def __repr__(self):
        return f"{self._kind.__name__} message, closed" if self._c is None else \
            f"<{self._kind.__name__} message, {xc_size(self._c.address)} bytes>"


def _release(view):
    try:
        view.release()
    except BufferError:
        pass            # an array of NumPy lies on it, which c.loans knows


# ---------------------------------------------------------------- the handshake

def _messages(kinds):
    return (pointer * len(kinds))(*(kind._message for kind in kinds)), len(kinds)


def hello(*kinds):
    """What to send first on a connection: which messages this program knows, and which version of them. In C++:
    handshake_hello<...>()."""
    messages, size = _messages(kinds), u32()
    xc_hello(*messages, None, byref(size))
    result = ctypes.create_string_buffer(size.value)
    _done(xc_hello(*messages, result, byref(size)))
    return result.raw


def check_hello(message, *kinds):
    """Compares the hello of the other end, which may come from anywhere. Returns the names of the messages that both have and
    cannot exchange, and raises Error if this is no hello."""
    message = bytes(message)
    different = (u8 * max(len(kinds), 1))()
    code = xc_check_hello(*_messages(kinds), message, len(message), different)
    names = [kind._message_name for kind, one in zip(kinds, different) if one]
    if code != OK and not names:
        raise failed(code)
    return names
