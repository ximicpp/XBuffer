"""gdb pretty-printers for XBuffer: (gdb) source <path>/xbuffer_gdb.py
They only read memory and call nothing in the program, so they work on a core
dump too. Little-endian hosts. contrib/debugger/README.md."""
import gdb
import gdb.printing

PAYLOAD_MAX, HEADER = 0x7FFFFFF8, 40   # XBufferCore::MAX_PAYLOAD, root_at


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


def head_of(val, unit):
    """A container head: where its content starts, its size, and what is wrong
    with it (or None), found before anything is read through it."""
    size, capacity, offset = int(val['size_']), int(val['capacity_']), int(val['data_delta'])
    bad = size > capacity or capacity * unit > PAYLOAD_MAX or (offset == 0) != (capacity == 0)
    return int(val['data_delta'].address) + offset, size, \
        '<corrupt: size %d, capacity %d, offset %d>' % (size, capacity, offset) if bad else None


def string(val, _):
    start, size, bad = head_of(val, 1)
    if int(val['capacity_']) >> 31:   # XString::inline_flag: the text is in the head
        start, size = int(val['data_delta'].address), int(val['capacity_']) >> 24 & 0x7F
        bad = '<corrupt: inline size %d>' % size if size > 10 else None
    if bad:
        return Shown(bad)
    # Lazy: gdb reads no more of it than "set print elements" allows.
    text = gdb.Value(start).cast(gdb.lookup_type('char').pointer()).lazy_string(length=size) if size else ''
    return Shown(text, hint='string')


def elements(val, type_):
    """XVector, XSet and XMap: where the elements start, how many, their type."""
    element = type_.fields()[0].type.strip_typedefs().template_argument(0)   # of the base XVectorCore<T>
    return head_of(val, element.sizeof) + (element,)


def container(val, type_):
    start, size, bad, element = elements(val, type_)
    name = short(type_)

    def items():
        for i in range(size):
            item = at(start + i * element.sizeof, element)
            try:
                item.fetch_lazy()
            except gdb.MemoryError as error:   # the elements after it are no better
                yield '[%d]' % i, '<%s>' % error
                return
            if name == 'XMap':
                yield 'key%d' % i, item['first']
                yield 'value%d' % i, item['second']
            else:
                yield '[%d]' % i, item

    if bad:
        return Shown('%s %s' % (name, bad))
    return Shown('%s of size %d' % (name, size), items(), 'map' if name == 'XMap' else 'array')


def optional(val, _):
    present = int(val['head_'][0]) == 1
    return Shown('XOptional', [('value', val['value_'])]) if present else Shown('XOptional, absent')


def variant(val, type_):
    types, storage = [], 1   # storage: XVariant::storage_size, where the index is
    for i in range(255 + 1):
        try:
            t = type_.template_argument(i).strip_typedefs()
        except (RuntimeError, gdb.error):   # past the last one
            break
        spare = short(t) == 'XVariantSpare'
        storage = max(storage, int(t.template_argument(0)) if spare else t.sizeof)
        types += [] if spare else [t]
    index = int(val['bytes_'][storage])
    if not 0 < index <= len(types):
        return Shown('XVariant, empty' if index == 0 else 'XVariant, unknown alternative %d' % index)
    return Shown('XVariant, %s' % types[index - 1], [('value', at(int(val['bytes_'].address), types[index - 1]))])


def buffer(val, type_):
    base, root = int(val['buffer_']['base_']), type_.template_argument(0)
    if base == 0:
        return Shown('XBuffer, no storage')
    header = at(base, gdb.lookup_type('xbuffer::XBufferCore::arena_header'))
    try:
        used, magic = int(header['used_end']), int(header['magic'])
    except gdb.MemoryError:
        return Shown('XBuffer, <corrupt: storage at 0x%x>' % base)
    error = str(val['ctl_']['sticky']).split('::')[-1] if int(val['ctl_']) else 'ok'
    text = 'XBuffer, %s, %d bytes' % (error if error == 'ok' else 'error ' + error, used)
    if magic & 0xFFFF != 0x4F58 or used < HEADER + root.sizeof:   # "XO"
        return Shown(text + ', no root')
    return Shown(text, [('root', at(base + HEADER, root))])


def resolve(path, base):
    """The address a proxy's path names, or a text that says why there is none."""
    path, type_ = plain(path)
    if short(type_) == 'RootPath':
        return base + int(path['off'])
    if short(type_) not in ('IndexPath', 'ArrayPath'):
        return 'by key'
    parent, index, of = resolve(path['parent'], base), int(path['index']), type_.template_argument(1).strip_typedefs()
    if isinstance(parent, str):
        return parent
    if short(type_) == 'IndexPath':
        parent, size, bad, of = elements(at(parent, of), of)
        if bad or index >= size:
            return 'index %d out of range' % index
    return parent + index * of.sizeof + int(path['sub'])


def proxy(val, type_):
    ctl, version = val['a']['ctl'], int(val['a']['version'])
    if int(ctl['version']) & 1 or version < int(ctl['birth']) or int(ctl['base']) == 0:
        return Shown('XRef, stale')
    where = resolve(val['path'], int(ctl['base']))
    if isinstance(where, str):
        return Shown('XRef, ' + where)
    return Shown('XRef', [('to', at(where, type_.template_argument(0)))])


def printer(show):
    def make(val):
        try:
            return show(*plain(val))
        except gdb.MemoryError as error:
            return Shown('<%s>' % error)
    return make


printers = gdb.printing.RegexpCollectionPrettyPrinter('xbuffer')
for name, show in (('String', string), ('(Vector|Set|Map)<.*>', container), ('Optional<.*>', optional),
                   ('Variant<.*>', variant), ('Buffer<.*>', buffer), ('Ref<.*>', proxy)):
    printers.add_printer(show.__name__, '^xbuffer::X%s$' % name, printer(show))
gdb.printing.register_pretty_printer(None, printers, replace=True)
