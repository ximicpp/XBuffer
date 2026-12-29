"""The native library of XBuffer (csharp/native/xbuffer_core.h), which does everything that takes or gives up memory."""
import ctypes
import os
import sys
from operator import index as to_index

INTERFACE = 66      # XC_INTERFACE

u8, u32, u64, pointer = ctypes.c_uint8, ctypes.c_uint32, ctypes.c_uint64, ctypes.c_void_p
address_of, byref = ctypes.addressof, ctypes.byref


class Error(Exception):
    """A call has failed, and nothing has changed. `code` is the name of the XErrc in C++, such as "damaged"."""

    def __init__(self, code, text):
        super().__init__(f"XBuffer: {text}")
        self.code = code


class OverLimit(Error):
    """The message is larger than the limit. It is there all the same when a buffer was sent or packed: `message`."""

    def __init__(self, message=None):
        super().__init__("over_limit", "the message is larger than the limit")
        self.message = message


OK, OVER_LIMIT, NO_MEMORY = 0, 1, 2
_ERRORS = {
    3: ("busy", "the message is inside its own transaction"),
    4: ("refused", "the transaction was refused"),
    5: ("no_space", "the memory for the result is too small"),
    6: ("wrong_type", "this is another message, or another version of its fields"),
    7: ("not_compact", "borrow() was used for a link that is not trusted: the sender has to use pack()"),
    8: ("damaged", "not a whole message, or on a link that is not trusted not what pack() writes"),
    9: ("misaligned", "the bytes do not start at a multiple of 8"),
    10: ("need_whole", "the frame does not follow from what the receiver holds"),
    255: ("other_library", "C++ and Python use different versions of XBuffer, or only one of them AddressSanitizer"),
}


def failed(code):
    """The exception for this result."""
    if code == NO_MEMORY:
        return MemoryError("XBuffer: there is not enough memory; nothing has changed")
    return OverLimit() if code == OVER_LIMIT else Error(*_ERRORS.get(code, ("unknown", f"error {code}")))


# ---------------------------------------------------------------- the library

def _load():
    names = {"win32": "xbuffer_core.dll", "darwin": "libxbuffer_core.dylib"}
    name = names.get(sys.platform, "libxbuffer_core.so")
    beside = os.path.join(os.path.dirname(os.path.abspath(__file__)), name)
    path = os.environ.get("XBUFFER_CORE") or (beside if os.path.exists(beside) else name)
    # The calls are short and use no Python, so they keep the interpreter's lock. 32-bit Windows needs its other convention.
    stdcall = sys.platform == "win32" and ctypes.sizeof(pointer) == 4
    try:
        library = (ctypes.WinDLL if stdcall else ctypes.PyDLL)(path)
    except OSError as error:
        raise ImportError(f"XBuffer: no native library: {error}. Build csharp/native and put {name} beside "
                          f"{os.path.dirname(beside)}{os.sep}__init__.py, or its path into XBUFFER_CORE") from None
    library.xc_abi.restype = u64
    if library.xc_abi() >> 32 != INTERFACE:
        raise ImportError(f"XBuffer: {path} has the interface {library.xc_abi() >> 32}, and this package needs {INTERFACE}; "
                          "take both from one version")
    return library


_library = _load()


def _function(name, result, *arguments):
    function = getattr(_library, name)
    function.restype, function.argtypes = result, arguments
    return function


# An XCtl*, an XType* and all others are plain addresses here.
xc_type = _function("xc_type", pointer, pointer)
xc_message = _function("xc_message", pointer, ctypes.c_char_p, u32, pointer, u32, pointer)
xc_shape = _function("xc_shape", None, pointer, pointer)
xc_new = _function("xc_new", pointer, pointer, u32)
xc_free = _function("xc_free", u32, pointer)
xc_attach = _function("xc_attach", u32, pointer, pointer)
xc_detach = _function("xc_detach", None, pointer)
xc_start_checks = _function("xc_start_checks", u32, pointer)
xc_stop_checks = _function("xc_stop_checks", None, pointer)
xc_take_memory = _function("xc_take_memory", u32, pointer)
xc_at = _function("xc_at", pointer, pointer, u32)
xc_look = _function("xc_look", u32, pointer, pointer, u32, u32, pointer)
xc_borrow = _function("xc_borrow", u32, pointer, pointer, pointer)
xc_tidy = _function("xc_tidy", u32, pointer)
xc_pack_into = _function("xc_pack_into", u32, pointer, pointer, pointer)
xc_load = _function("xc_load", u32, pointer, pointer, u32, u32, u32)
xc_prepare = _function("xc_prepare", u32, pointer, pointer, u32, u32, pointer)
xc_commit = _function("xc_commit", u32, pointer, pointer, u32, u32, u32)
xc_clear = _function("xc_clear", u32, pointer)
xc_reserve = _function("xc_reserve", u32, pointer, u32)
xc_copy = _function("xc_copy", u32, pointer, pointer)
xc_set_limit = _function("xc_set_limit", None, pointer, u32)
xc_size = _function("xc_size", u32, pointer)
xc_memory = _function("xc_memory", u32, pointer)
xc_hello = _function("xc_hello", u32, pointer, u32, pointer, pointer)
xc_check_hello = _function("xc_check_hello", u32, pointer, u32, pointer, u32, pointer)
xc_push = _function("xc_push", pointer, pointer, pointer, pointer, pointer)
xc_insert = _function("xc_insert", pointer, pointer, pointer, pointer, u32, u32, pointer)
xc_insert_text = _function("xc_insert_text", None, pointer, pointer, u32, pointer, u32)
xc_assign = _function("xc_assign", None, pointer, pointer, pointer, pointer, u32)
xc_erase = _function("xc_erase", None, pointer, pointer, pointer, u32, u32)
xc_erase_marked = _function("xc_erase_marked", None, pointer, pointer, pointer, pointer)
xc_resize = _function("xc_resize", None, pointer, pointer, pointer, u32)
xc_find = _function("xc_find", pointer, pointer, pointer, pointer, pointer, u32, pointer)
xc_value = _function("xc_value", pointer, pointer, pointer, pointer, u32)
xc_insert_entry = _function("xc_insert_entry", pointer, pointer, pointer, pointer, u32, pointer, u32)
xc_erase_entry = _function("xc_erase_entry", None, pointer, pointer, pointer, u32)
xc_reserve_elements = _function("xc_reserve_elements", None, pointer, pointer, pointer, u32)
xc_clear_elements = _function("xc_clear_elements", None, pointer, pointer, pointer)
xc_set_text = _function("xc_set_text", None, pointer, pointer, pointer, u32)
xc_emplace = _function("xc_emplace", pointer, pointer, pointer, pointer)
xc_reset = _function("xc_reset", None, pointer, pointer, pointer)
xc_copy_value = _function("xc_copy_value", None, pointer, pointer, pointer, pointer, pointer)


# ---------------------------------------------------------------- the control block

EMPTY, UNTOUCHED, HELD, GONE = 1, 2, 3, 4       # Control.enter
MOST_BYTES = 2 ** 31 - 8


class Control(ctypes.Structure):
    """XCtl, the beginning of an XBuffer<T> in C++. Nothing is kept twice, so both languages see the same message.

    Every view holds one of these, and so does whoever uses memory of the message (Loan). When the last one has gone, the message
    is given back, or left to its owner in C++. The memory of the block itself is never given back to the system: a view that
    outlives its message finds another `stamp` in it.
    """
    _fields_ = [("first", ctypes.c_size_t), ("last", ctypes.c_size_t), ("first_bytes", u32), ("last_from", u32),
                ("last_bytes", u32), ("room_first", u32), ("room_last", u32), ("stamp", u32), ("current", u32), ("enter", u32),
                ("version", u64)]
    __slots__ = "address", "loans", "borrowed", "attached", "watched"

    def __del__(self, stop_checks=xc_stop_checks, detach=xc_detach, free=xc_free):
        if self.address:
            if self.watched:
                stop_checks(self.address)
            (detach if self.attached else free)(self.address)
            self.address = 0


def control_at(address, attached=False, watched=False):
    c = Control.from_address(address)
    c.address, c.loans, c.borrowed, c.attached, c.watched = address, {}, {}, attached, False
    if watched:
        c.watched = xc_start_checks(address) == OK
    return c


def new_control(message, limit, watched=False):
    address = xc_new(message, limit)
    if not address:
        raise failed(NO_MEMORY)
    return control_at(address, False, watched)


def look(c, place, size, number):
    """The slow way of every access: a view whose number is not c.stamp wants to read or change `size` bytes at `place`.

    Returns the number for views that are taken from this one, or raises: then the view has ended. It is also how checks and
    transactions see what is done, because `stamp` is 0 as long as there is one.
    """
    why = u32()
    if c.enter != GONE and c.address:
        now = xc_look(c.address, place, size, number, byref(why))
        if now:
            return now
    raise ReferenceError(
        "XBuffer: this element was removed, or its container has moved it; take it from the container again" if why.value == 2 else
        "XBuffer: the message was sent, received into, laid out anew or closed since this was taken; take it from root again")


def content(c, at):
    """The address to which a handle leads. The message is in one piece, or in several while it grows."""
    at &= ~7
    if at < c.first_bytes:
        return c.first + at
    there = at - c.last_from
    return c.last + there if 0 <= there < c.last_bytes else xc_at(c.address, at)


def count_for(count, stride=1):
    """`count` for a call that takes a u32: ctypes would drop the upper bits of any other number and say nothing. It is at most what
    a message can hold of elements with `stride` bytes."""
    count = to_index(count)
    if not 0 <= count <= MOST_BYTES // stride:
        raise OverflowError(f"XBuffer: {count} elements or bytes: a message has 0 to {MOST_BYTES} bytes")
    return count


def size_for(size):
    """The same for sizes and limits: those of more than a message can have are over every limit, and limit nothing."""
    return min(count_for(size) if size < 0 else to_index(size), 2 ** 32 - 1)


def up8(size):
    return (size + 7) & ~7


class Loan:
    """Somebody else uses memory of a message. Until this ends, nothing may move the memory or give it back."""
    __slots__ = "control", "loans", "place"

    def __init__(self, control, loans, place):
        self.control, self.loans, self.place = control, loans, place
        loans[place] = loans.get(place, 0) + 1

    def __del__(self):
        if self.loans[self.place] == 1:
            del self.loans[self.place]
        else:
            self.loans[self.place] -= 1


_KINDS_OF_MEMORY = {}


def lend(control, loans, place, size):
    """These bytes of the message as an object with the buffer protocol. The loan ends with the last object that uses it. It is
    one of control.loans, for a part that the program can write to, or of control.borrowed, for all of it as it is sent."""
    kind = _KINDS_OF_MEMORY.get(size)
    if kind is None:    # making a type takes 15 us, and few sizes come again and again
        if len(_KINDS_OF_MEMORY) >= 64:
            _KINDS_OF_MEMORY.clear()
        kind = _KINDS_OF_MEMORY[size] = u8 * size
    memory = kind.from_address(place)
    memory.loan = Loan(control, loans, place)
    return memory


def in_use():
    return BufferError("XBuffer: an array of NumPy, or a slice of what borrow() or prepare() gave, still uses the memory of this "
                       "message; let go of it first (del)")
