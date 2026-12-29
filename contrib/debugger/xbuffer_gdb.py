"""gdb pretty-printers for XBuffer: (gdb) source <path>/xbuffer_gdb.py
They only read memory and call nothing in the program, so they work on a core
dump too. Little-endian hosts. contrib/debugger/README.md."""
import gdb
import gdb.printing

MESSAGE_MAX, HEADER, ROOM = 0x7FFFFFF8, 32, 8   # docs/FORMAT.md
EMPTY, EXACT, INLINE, ROOMY = range(4)          # the state in the two low bits of a head


class Shown:
    """What gdb prints: a text, and named children, read only as gdb asks."""

    def __init__(self, text, children=(), hint=None):
        self.text, self.items, self.hint = text, children, hint

    def to_string(self):
        return self.text

    def children(self):
        return iter(self.items)

    def display_hint(self):
        return self.hint


def plain(val):
    """The object behind a reference, and its type without typedefs."""
    if val.type.strip_typedefs().code in (gdb.TYPE_CODE_REF, gdb.TYPE_CODE_RVALUE_REF):
        val = val.referenced_value()
    return val, val.type.strip_typedefs().unqualified()


def short(type_):
    return str(type_.strip_typedefs()).split('<')[0].split('::')[-1]


def at(address, type_):
    return gdb.Value(address).cast(type_.pointer()).dereference()


def u32(address):
    return int(at(address, gdb.lookup_type('unsigned int')))


def block_of(val, unit):
    """What a head says: where its elements start, how many there are, and what is
    wrong with it (or None), found before anything is read through it."""
    word, size = int(val['mHead']['place']) & (1 << 64) - 1, int(val['mHead']['size'])
    state, distance = word & 3, word & ~3
    start = int(val.address) + (distance - (1 << 64) if distance >> 63 else distance)
    bad = size * unit > MESSAGE_MAX or word != 0 and distance == 0 if state in (EXACT, ROOMY) else word != 0 or size != 0
    if not bad and state == ROOMY:
        bad = u32(start - ROOM) < size
    return start, size, '<corrupt: word 0x%x, size %d>' % (word, size) if bad else None


def string(val, _):
    word = int(val['mHead']['place']) & (1 << 64) - 1
    if word & 3 == INLINE:   # byte 0 has the length, the characters follow
        start, size = int(val.address) + 1, word >> 2 & 0x3F
        bad = '<corrupt: inline size %d>' % size if not 1 <= size <= 10 else None
    else:
        start, size, bad = block_of(val, 1)
    if bad:
        return Shown(bad)
    # Lazy: gdb reads no more of it than "set print elements" allows.
    text = gdb.Value(start).cast(gdb.lookup_type('char').pointer()).lazy_string(length=size) if size else ''
    return Shown(text, hint='string')


def elements(addresses, element):
    """The elements one by one. If one cannot be read, those behind it are no better."""
    for address in addresses:
        try:
            item = at(address(), element)
            item.fetch_lazy()
        except gdb.MemoryError as error:
            yield '<%s>' % error
            return
        yield item


def vector(val, type_):
    element = type_.template_argument(0)
    start, size, bad = block_of(val, element.sizeof)
    if bad:
        return Shown('XVector ' + bad)
    items = elements((lambda i=i: start + i * element.sizeof for i in range(size)), element)
    return Shown('XVector of size %d' % size, (('[%d]' % i, item) for i, item in enumerate(items)), 'array')


def map_(val, type_):
    entry, key = gdb.lookup_type(str(type_) + '::Entry'), type_.template_argument(0).strip_typedefs()
    start, size, bad = block_of(val, entry.sizeof)
    if bad:
        return Shown('XMap ' + bad)
    # With signposts in use, those in front of the room say which entry comes next.
    signs = int(val['mHead']['place']) & 3 == ROOMY and size != 0 and u32(start - 4) & 1
    step = 4 + (8 if short(key) == 'XString' else (key.sizeof + 3) & ~3)

    def address(i):
        return start + (u32(start - ROOM - i * step - 4) if signs else i * entry.sizeof)

    def parts():
        for i, item in enumerate(elements((lambda i=i: address(i) for i in range(size)), entry)):
            if isinstance(item, str):
                yield 'key%d' % i, item
                yield 'value%d' % i, ''
            else:
                yield 'key%d' % i, item['first']
                yield 'value%d' % i, item['second']

    return Shown('XMap of size %d' % size, parts(), 'map')


def optional(val, type_):
    if int(val['mHas'][0]) == 0:
        return Shown('XOptional, empty')
    return Shown('XOptional', [('value', at(int(val.address), type_.template_argument(0)))])


def buffer(val, type_):
    state = val['mBuffer']
    data, root = int(state['data']), type_.template_argument(0)
    if data == 0:
        return Shown('XBuffer, empty')
    return Shown('XBuffer, %d bytes' % int(state['used']), [('root', at(data + HEADER, root))])


def printer(show):
    def make(val):
        try:
            return show(*plain(val))
        except gdb.MemoryError as error:
            return Shown('<%s>' % error)
    return make


printers = gdb.printing.RegexpCollectionPrettyPrinter('xbuffer')
for name, show in (('String', string), ('Vector<.*>', vector), ('Map<.*>', map_), ('Optional<.*>', optional),
                   ('Buffer<.*>', buffer)):
    printers.add_printer(name, '^xbuffer::X%s$' % name, printer(show))
gdb.printing.register_pretty_printer(None, printers, replace=True)
