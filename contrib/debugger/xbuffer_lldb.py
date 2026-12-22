"""lldb formatters for XBuffer: (lldb) command script import <path>/xbuffer_lldb.py
They only read memory and call nothing in the program, so they work on a core
dump too. Little-endian hosts. contrib/debugger/README.md."""
import lldb

PAYLOAD_MAX, HEADER = 0x7FFFFFF8, 40   # XBufferCore::MAX_PAYLOAD, root_at
TEXT_MAX = 1024                        # characters of a string shown, lldb's own default


def plain(val):
    """The object itself: behind a reference, with its real members."""
    val = val.Dereference() if val.GetType().IsReferenceType() else val
    return val.GetNonSyntheticValue()


def bare(type_):
    return type_.GetCanonicalType().GetUnqualifiedType()


def short(type_):
    return bare(type_).GetName().split('<')[0].split('::')[-1]


def argument(type_, index):
    return bare(type_).GetTemplateArgumentType(index)


def member(val, *names):
    for name in names:
        val = val.GetChildMemberWithName(name).GetNonSyntheticValue()
    return val


def number(val, *names):
    return member(val, *names).GetValueAsUnsigned(0)


def read(val, address, size):
    error = lldb.SBError()
    data = val.GetProcess().ReadMemory(address, size, error) if size else b''
    return data if error.Success() else None


def head_of(val, unit):
    """A container head: where its content starts, its size, and what is wrong
    with it (or None), found before anything is read through it."""
    size, capacity, offset = number(val, 'size_'), number(val, 'capacity_'), member(val, 'data_delta').GetValueAsSigned(0)
    bad = '<corrupt: size %d, capacity %d, offset %d>' % (size, capacity, offset)
    if member(val, 'size_').GetError().Fail():
        bad = '<no memory at 0x%x>' % val.GetLoadAddress()
    elif size <= capacity and capacity * unit <= PAYLOAD_MAX and (offset == 0) == (capacity == 0):
        bad = None
    return member(val, 'data_delta').GetLoadAddress() + offset, size, bad


def string(val, _):
    val = plain(val)
    start, size, bad = head_of(val, 1)
    if number(val, 'capacity_') >> 31:   # XString::inline_flag: the text is in the head
        start, size = member(val, 'data_delta').GetLoadAddress(), number(val, 'capacity_') >> 24 & 0x7F
        bad = '<corrupt: inline size %d>' % size if size > 10 else None
    text = b'' if bad else read(val, start, min(size, TEXT_MAX))
    if bad or text is None:
        return bad or '<no memory at 0x%x>' % start
    text = text.decode('utf-8', 'backslashreplace').replace('"', '\\"').replace('\n', '\\n')
    return '"%s"%s' % (text, '...' if size > TEXT_MAX else '')


def container(val, type_):
    """XVector, XSet and XMap: a text, and the elements as (address, count, type)."""
    element = argument(type_.GetDirectBaseClassAtIndex(0).GetType(), 0)   # of the base XVectorCore<T>
    start, size, bad = head_of(val, element.GetByteSize())
    return bad or 'size=%d' % size, (start, 0 if bad else size, element)


def optional(val, _):
    value = member(val, 'value_')
    if member(val, 'head_').GetChildAtIndex(0).GetValueAsUnsigned(0) != 1:
        return 'absent', None
    return '', ('value', value.GetLoadAddress(), value.GetType())


def variant(val, type_):
    types, storage = [], 1   # storage: XVariant::storage_size, where the index is
    for t in (argument(type_, i) for i in range(type_.GetNumberOfTemplateArguments())):
        spare = short(t) == 'XVariantSpare'   # XVariantSpare<N, A>
        size = int(bare(t).GetName().split('<')[1].split(',')[0].rstrip('UL')) if spare else t.GetByteSize()
        storage = max(storage, size)
        types += [] if spare else [t]
    index = member(val, 'bytes_').GetChildAtIndex(storage).GetValueAsUnsigned(0)
    if not 0 < index <= len(types):
        return 'empty' if index == 0 else 'unknown alternative %d' % index, None
    return types[index - 1].GetName(), ('value', member(val, 'bytes_').GetLoadAddress(), types[index - 1])


def buffer(val, type_):
    base, root = number(val, 'buffer_', 'base_'), argument(type_, 0)
    if not root.IsValid():   # lldb 18 does not read this argument from GCC's debug information
        root = val.GetTarget().FindFirstType(type_.GetName().partition('<')[2][:-1].strip())
    header = read(val, base, HEADER) if base else None
    if header is None:
        return '<corrupt: storage at 0x%x>' % base if base else 'no storage', None
    used, error = int.from_bytes(header[24:28], 'little'), member(val, 'ctl_', 'sticky')   # arena_header::used_end
    text = '%s, %d bytes' % ('error ' + error.GetValue() if error.GetValueAsUnsigned(0) else 'ok', used)
    if header[:2] != b'XO' or used < HEADER + root.GetByteSize():
        return text + ', no root', None
    return text, ('root', base + HEADER, root)


def resolve(path, base):
    """The address a proxy's path names, or a text that says why there is none."""
    kind = short(path.GetType())
    if kind == 'RootPath':
        return base + number(path, 'off')
    if kind not in ('IndexPath', 'ArrayPath'):
        return 'by key'
    parent, index, of = resolve(member(path, 'parent'), base), number(path, 'index'), argument(path.GetType(), 1)
    if isinstance(parent, str):
        return parent
    if kind == 'IndexPath':
        parent, size, of = container(plain(path.CreateValueFromAddress('of', parent, of)), bare(of))[1]
        if index >= size:
            return 'index %d out of range' % index
    return parent + index * of.GetByteSize() + number(path, 'sub')


def proxy(val, type_):
    ctl = member(val, 'a', 'ctl')
    if number(ctl, 'version') & 1 or number(val, 'a', 'version') < number(ctl, 'birth') or number(ctl, 'base') == 0:
        return 'stale', None
    where = resolve(member(val, 'path'), number(ctl, 'base'))
    return (where, None) if isinstance(where, str) else ('', ('to', where, argument(type_, 0)))


SHOW = {'XVector': container, 'XSet': container, 'XMap': container, 'XOptional': optional, 'XVariant': variant,
        'XBuffer': buffer, 'XRef': proxy}


def show(val):
    val = plain(val)
    return SHOW[short(val.GetType())](val, bare(val.GetType()))


def summary(val, _):
    return show(val)[0]


class Children:
    """The elements of a container, or the one named value of the others."""

    def __init__(self, val, _):
        self.val = val

    def update(self):
        first, second, self.type = show(self.val)[1] or (0, 0, None)
        self.name, self.start = (first, second) if isinstance(first, str) else (None, first)
        self.count = 1 if self.name else second

    def num_children(self):
        return self.count

    def has_children(self):
        return self.count != 0

    def get_child_index(self, name):
        return 0 if name == self.name else int(name.strip('[]')) if name.strip('[]').isdigit() else -1

    def get_child_at_index(self, i):
        if not 0 <= i < self.count:
            return None
        return self.val.CreateValueFromAddress(self.name or '[%d]' % i, self.start + i * self.type.GetByteSize(), self.type)


def __lldb_init_module(debugger, _):
    names = '-x "^xbuffer::X(Vector|Set|Map|Optional|Variant|Buffer|Ref)<.+>$"'
    for command in ('summary add -w xbuffer -F %s.string xbuffer::XString' % __name__,
                    'summary add -w xbuffer -e -F %s.summary %s' % (__name__, names),
                    'synthetic add -w xbuffer -l %s.Children %s' % (__name__, names), 'category enable xbuffer'):
        debugger.HandleCommand('type ' + command)
