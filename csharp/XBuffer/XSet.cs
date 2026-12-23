using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // XSet of numbers or enums: a sorted array without duplicates.
    public readonly unsafe struct XSet<K> : IXView<XSet<K>>, IXList where K : unmanaged {
        static class Table {
            internal static readonly XTypeRef Type = XT.Set(XKey<K>.Type);
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XSet(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XSet<K> IXView<XSet<K>>.At(XCtl* c, uint offset, uint version) => new XSet<K>(c, offset, version);
        int IXView<XSet<K>>.Stride => sizeof(XHead);
        int IXView<XSet<K>>.Align => 4;
        XTypeRef IXView<XSet<K>>.Type => Table.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }
        // In key order, in the buffer: valid until the buffer changes.
        public ReadOnlySpan<K> Span {
            [MethodImpl(XT.Inline)]
            get {
                var h = XCtl.Head(c, o, v);
                return new ReadOnlySpan<K>((byte*)h + h->delta, (int)h->size);
            }
        }
        public K this[int index] => Span[index];

        public bool Contains(K key) {
            XSorted.Find(XCtl.Head(c, o, v), sizeof(K), key, out bool found);
            return found;
        }
        // False: it was there already.
        public bool Add(K key) {
            XSorted.Make(c, Type, XCtl.Offset(c, o, v), sizeof(K), key, out bool made);
            return made;
        }
        public bool Remove(K key) {
            uint h = XCtl.Offset(c, o, v), i = XSorted.Find((XHead*)(c->image + h), sizeof(K), key, out bool found);
            if (found) XCtl.Remove(c, Type, h, i);
            return found;
        }
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));
        // As that of a vector: by position, it looks at the set again at each step.
        public XVector<K>.Enumerator GetEnumerator() => new XVector<K>(c, o, v).GetEnumerator();
    }

    // XSet<XString>.
    public readonly unsafe struct XStringSet : IXView<XStringSet>, IXList {
        static class Table {
            internal static readonly XTypeRef Type = XT.Set(XT.String);
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XStringSet(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XStringSet IXView<XStringSet>.At(XCtl* c, uint offset, uint version) => new XStringSet(c, offset, version);
        int IXView<XStringSet>.Stride => sizeof(XHead);
        int IXView<XStringSet>.Align => 4;
        XTypeRef IXView<XStringSet>.Type => Table.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }
        public XKeyString this[int index] =>
            new XKeyString(c, XSorted.Element(c, XCtl.Offset(c, o, v), sizeof(XHead), index), c->version);

        public bool Contains(ReadOnlySpan<byte> utf8) {
            XSorted.Find(XCtl.Head(c, o, v), sizeof(XHead), utf8, out bool found);
            return found;
        }
        // False: it was there already.
        public bool Add(ReadOnlySpan<byte> utf8) {
            XSorted.Make(c, Type, XCtl.Offset(c, o, v), sizeof(XHead), utf8, out bool made);
            return made;
        }
        public bool Remove(ReadOnlySpan<byte> utf8) {
            uint h = XCtl.Offset(c, o, v), i = XSorted.Find((XHead*)(c->image + h), sizeof(XHead), utf8, out bool found);
            if (found) XCtl.Remove(c, Type, h, i);
            return found;
        }
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));

        public bool Contains(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Contains(utf8.Bytes);
        }
        public bool Add(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Add(utf8.Bytes);
        }
        public bool Remove(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Remove(utf8.Bytes);
        }

        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            XStringSet set;
            int index;
            internal Enumerator(XStringSet set) { this.set = set; index = -1; }
            public XKeyString Current => set[index];
            public bool MoveNext() {
                set = XCtl.Now(set, set.c, set.o, set.v);
                return ++index < XCtl.Size(set.c, set.o);
            }
        }
    }
}
