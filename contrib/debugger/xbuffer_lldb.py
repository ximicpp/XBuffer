"""lldb formatters for XBuffer: (lldb) command script import <path>/xbuffer_lldb.py
They only read memory and call nothing in the program, so they work on a core
dump too. Little-endian hosts. contrib/debugger/README.md."""
import lldb

MESSAGE_MAX, HEADER, ROOM = 0x7FFFFFF8, 32, 8   # docs/FORMAT.md
EMPTY, EXACT, INLINE, ROOMY = range(4)          # the state in the two low bits of a head
TEXT_MAX = 1024                                 # characters of a string shown, lldb's own default
ENTRIES = {}                                    # name -> type of the entries of a map


def plain(val):
    """The object itself: behind a reference, with its real members."""
    val = val.Dereference() if val.GetType().IsReferenceType() else val
    return val.GetNonSyntheticValue()


def bare(type_):
    return type_.GetCanonicalType().GetUnqualifiedType()


def short(type_):
    return bare(type_).GetName().split('<')[0].split('::')[-1]


def argument(val, index):
    """A template argument of the type of a value."""
    type_ = bare(val.GetType())
    found = type_.GetTemplateArgumentType(index)
    if not found.IsValid():   # lldb 18 does not read this argument from GCC's debug information
        found = val.GetTarget().FindFirstType(type_.GetName().partition('<')[2][:-1].strip())
    return found


def read(val, address, size):
    error = lldb.SBError()
    data = val.GetProcess().ReadMemory(address & (1 << 64) - 1, size, error) if size else b''
    return data if error.Success() else None


def number(val, address, size):
    data = read(val, address, size)
    return None if data is None else int.from_bytes(data, 'little')


def nowhere(address):
    return '<no memory at 0x%x>' % (address & (1 << 64) - 1)


def block_of(val, unit):
    """What a head says: its word, where its elements start, how many there are, and
    what is wrong with it (or None), found before anything is read through it."""
    head = val.GetLoadAddress()
    word, size = number(val, head, 8), number(val, head + 8, 4)
    if word is None or size is None:
        return 0, head, 0, nowhere(head)
    state, distance = word & 3, word & ~3
    start = head + (distance - (1 << 64) if distance >> 63 else distance)
    bad = size * unit > MESSAGE_MAX or word != 0 and distance == 0 if state in (EXACT, ROOMY) else word != 0 or size != 0
    if not bad and state == ROOMY:
        room = number(val, start - ROOM, 4)
        if room is None:
            return word, start, 0, nowhere(start)
        bad = room < size
    return word, start, size, '<corrupt: word 0x%x, size %d>' % (word, size) if bad else None


def string(val, _):
    val = plain(val)
    word, start, size, bad = block_of(val, 1)
    if word & 3 == INLINE:   # byte 0 has the length, the characters follow
        start, size = val.GetLoadAddress() + 1, word >> 2 & 0x3F
        bad = '<corrupt: inline size %d>' % size if not 1 <= size <= 10 else None
    text = b'' if bad else read(val, start, min(size, TEXT_MAX))
    if bad or text is None:
        return bad or nowhere(start)
    text = text.decode('utf-8', 'backslashreplace').replace('"', '\\"').replace('\n', '\\n')
    return '"%s"%s' % (text, '...' if size > TEXT_MAX else '')


# Each of these returns a text and what to show below it: (name of a child, its address, its type) one by one, and how many.
def vector(val):
    element = argument(val, 0)
    _, start, size, bad = block_of(val, element.GetByteSize())
    return bad or 'size=%d' % size, 0 if bad else size, lambda i: ('[%d]' % i, start + i * element.GetByteSize(), element)


def entry_of(val):
    """The type of a map's entries. lldb finds a type inside a template by its own name only."""
    name = bare(val.GetType()).GetName() + '::Entry'
    if name not in ENTRIES:
        found = val.GetTarget().FindTypes('Entry')
        ENTRIES.update((type_.GetName(), type_) for type_ in map(found.GetTypeAtIndex, range(found.GetSize())))
    return ENTRIES.get(name, lldb.SBType())


def map_(val):
    entry = entry_of(val)
    word, start, size, bad = block_of(val, entry.GetByteSize())
    # With signposts in use, those in front of the room say which entry comes next.
    signs = not bad and word & 3 == ROOMY and size and (number(val, start - 4, 4) or 0) & 1
    key = argument(val, 0)
    step = 4 + (8 if short(key) == 'XString' else (key.GetByteSize() + 3) & ~3)

    def child(i):
        at = (number(val, start - ROOM - i * step - 4, 4) or 0) if signs else i * entry.GetByteSize()
        return '[%d]' % i, start + at, entry

    return bad or 'size=%d' % size, 0 if bad else size, child


def optional(val):
    if not number(val, val.GetChildMemberWithName('mHas').GetLoadAddress(), 1):
        return 'empty', 0, None
    return '', 1, lambda _: ('value', val.GetLoadAddress(), argument(val, 0))


def buffer(val):
    state = val.GetChildMemberWithName('mBuffer').GetNonSyntheticValue()
    data = state.GetChildMemberWithName('data').GetValueAsUnsigned(0)
    if data == 0:
        return 'empty', 0, None
    used = state.GetChildMemberWithName('used').GetValueAsUnsigned(0)
    return '%d bytes' % used, 1, lambda _: ('root', data + HEADER, argument(val, 0))


SHOW = {'XVector': vector, 'XMap': map_, 'XOptional': optional, 'XBuffer': buffer}


def show(val):
    val = plain(val)
    return SHOW[short(val.GetType())](val)


def summary(val, _):
    return show(val)[0]


class Children:
    """The elements of a container, or the one named value of the others."""

    def __init__(self, val, _):
        self.val = val

    def update(self):
        _, self.count, self.child = show(self.val)

    def num_children(self):
        return self.count

    def has_children(self):
        return self.count != 0

    def get_child_index(self, name):
        if name.strip('[]').isdigit():
            return int(name.strip('[]'))
        return 0 if self.count == 1 and self.child(0)[0] == name else -1

    def get_child_at_index(self, i):
        return self.val.CreateValueFromAddress(*self.child(i)) if 0 <= i < self.count else None


def __lldb_init_module(debugger, _):
    names = '-x "^xbuffer::X(Vector|Map|Optional|Buffer)<.+>$"'
    for command in ('summary add -w xbuffer -F %s.string xbuffer::XString' % __name__,
                    'summary add -w xbuffer -e -F %s.summary %s' % (__name__, names),
                    'synthetic add -w xbuffer -l %s.Children %s' % (__name__, names), 'category enable xbuffer'):
        debugger.HandleCommand('type ' + command)
