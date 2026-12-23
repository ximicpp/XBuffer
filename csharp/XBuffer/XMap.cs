using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

// XMap: an array of entries sorted by key. A map is read and written by key,
// or by index in key order; `foreach (var (key, value) in map)` visits it.
namespace XBufferNet {
    // Number or enum keys, values without containers.
    public readonly unsafe struct XMap<K, T> : IXView<XMap<K, T>>, IXList, IXMapLayout where K : unmanaged where T : unmanaged {
        // The C++ entry {key, value}.
        struct Entry {
            public K key;
            public T value;
        }
        static int EntrySize { [MethodImpl(XT.Inline)] get => sizeof(Entry); }
        static int Skip { [MethodImpl(XT.Inline)] get { Entry e; return (int)((byte*)&e.value - (byte*)&e); } }
        static class Table {
            internal static readonly XTypeRef Type = XT.MapOf(XKey<K>.Type, XT.Element<T>(), EntrySize, Skip);
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XMap(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XMap<K, T> IXView<XMap<K, T>>.At(XCtl* c, uint offset, uint version) => new XMap<K, T>(c, offset, version);
        int IXView<XMap<K, T>>.Stride => sizeof(XHead);
        int IXView<XMap<K, T>>.Align => 4;
        XTypeRef IXView<XMap<K, T>>.Type => Table.Type;
        int IXMapLayout.EntrySize => EntrySize;
        int IXMapLayout.ValueAt => Skip;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }
        uint At(int index) => XSorted.Element(c, XCtl.Offset(c, o, v), EntrySize, index);
        public K KeyAt(int index) => *(K*)(c->image + At(index));
        public T ValueAt(int index) => *Value(At(index));
        T* Value(uint entry) => (T*)(c->image + entry + Skip);

        public bool ContainsKey(K key) {
            XSorted.Find(XCtl.Head(c, o, v), EntrySize, key, out bool found);
            return found;
        }
        public bool TryGetValue(K key, out T value) {
            uint h = XCtl.Offset(c, o, v);
            int i = (int)XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            value = found ? *Value(XSorted.Element(c, h, EntrySize, i)) : default;
            return found;
        }
        // Throws KeyNotFoundException when the key is missing.
        public T this[K key] {
            get {
                if (!TryGetValue(key, out T value)) XThrow.Key();
                return value;
            }
        }
        // Adds the key, or changes its value.
        public void Set(K key, T value) => *Value(XSorted.Make(c, Type, XCtl.Offset(c, o, v), EntrySize, key, out _)) = value;
        public bool Remove(K key) {
            uint h = XCtl.Offset(c, o, v), i = XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            if (found) XCtl.Remove(c, Type, h, i);
            return found;
        }
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));

        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            XMap<K, T> map;
            int index;
            internal Enumerator(XMap<K, T> map) { this.map = map; index = -1; }
            public KeyValuePair<K, T> Current => new KeyValuePair<K, T>(map.KeyAt(index), map.ValueAt(index));
            public bool MoveNext() {
                map = XCtl.Now(map, map.c, map.o, map.v);
                return ++index < XCtl.Size(map.c, map.o);
            }
        }
    }

    // Number or enum keys, values with strings or containers.
    public readonly unsafe struct XMapOf<K, V> : IXView<XMapOf<K, V>>, IXList, IXMapLayout where K : unmanaged where V : struct, IXView<V> {
        // The C++ entry {key, value}.
        static int Skip { [MethodImpl(XT.Inline)] get => XSorted.Up(sizeof(K), default(V).Align); }
        static int EntrySize {
            [MethodImpl(XT.Inline)]
            get => XSorted.Up(Skip + default(V).Stride, Math.Max(sizeof(K), default(V).Align));
        }
        static class Table {
            internal static readonly XTypeRef Type = XT.MapOf(XKey<K>.Type, default(V).Type, EntrySize, Skip);
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XMapOf(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XMapOf<K, V> IXView<XMapOf<K, V>>.At(XCtl* c, uint offset, uint version) => new XMapOf<K, V>(c, offset, version);
        int IXView<XMapOf<K, V>>.Stride => sizeof(XHead);
        int IXView<XMapOf<K, V>>.Align => 4;
        XTypeRef IXView<XMapOf<K, V>>.Type => Table.Type;
        int IXMapLayout.EntrySize => EntrySize;
        int IXMapLayout.ValueAt => Skip;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }
        uint At(int index) => XSorted.Element(c, XCtl.Offset(c, o, v), EntrySize, index);
        public K KeyAt(int index) => *(K*)(c->image + At(index));
        public V ValueAt(int index) => Value(At(index));
        V Value(uint entry) => default(V).At(c, entry + (uint)Skip, c->version);

        public bool ContainsKey(K key) {
            XSorted.Find(XCtl.Head(c, o, v), EntrySize, key, out bool found);
            return found;
        }
        public bool TryGetValue(K key, out V value) {
            uint h = XCtl.Offset(c, o, v);
            int i = (int)XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            value = found ? Value(XSorted.Element(c, h, EntrySize, i)) : default(V).At(XCtl.Nothing, 0, 0);
            return found;
        }
        // Throws KeyNotFoundException when the key is missing.
        public V this[K key] {
            get {
                if (!TryGetValue(key, out V value)) XThrow.Key();
                return value;
            }
        }
        // The value of this key; a new empty one when it is missing.
        public V GetOrAdd(K key) => Value(XSorted.Make(c, Type, XCtl.Offset(c, o, v), EntrySize, key, out _));
        public bool Remove(K key) {
            uint h = XCtl.Offset(c, o, v), i = XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            if (found) XCtl.Remove(c, Type, h, i);
            return found;
        }
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));

        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            XMapOf<K, V> map;
            int index;
            internal Enumerator(XMapOf<K, V> map) { this.map = map; index = -1; }
            public KeyValuePair<K, V> Current => new KeyValuePair<K, V>(map.KeyAt(index), map.ValueAt(index));
            public bool MoveNext() {
                map = XCtl.Now(map, map.c, map.o, map.v);
                return ++index < XCtl.Size(map.c, map.o);
            }
        }
    }

    // String keys, values without containers.
    public readonly unsafe struct XStringMap<T> : IXView<XStringMap<T>>, IXList, IXMapLayout where T : unmanaged {
        // The C++ entry {key, value}.
        struct Entry {
            public XHead key;
            public T value;
        }
        static int EntrySize { [MethodImpl(XT.Inline)] get => sizeof(Entry); }
        static int Skip { [MethodImpl(XT.Inline)] get { Entry e; return (int)((byte*)&e.value - (byte*)&e); } }
        static class Table {
            internal static readonly XTypeRef Type = XT.MapOf(XT.String, XT.Element<T>(), EntrySize, Skip);
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XStringMap(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XStringMap<T> IXView<XStringMap<T>>.At(XCtl* c, uint offset, uint version) => new XStringMap<T>(c, offset, version);
        int IXView<XStringMap<T>>.Stride => sizeof(XHead);
        int IXView<XStringMap<T>>.Align => 4;
        XTypeRef IXView<XStringMap<T>>.Type => Table.Type;
        int IXMapLayout.EntrySize => EntrySize;
        int IXMapLayout.ValueAt => Skip;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }
        uint At(int index) => XSorted.Element(c, XCtl.Offset(c, o, v), EntrySize, index);
        public XKeyString KeyAt(int index) => new XKeyString(c, At(index), c->version);
        public T ValueAt(int index) => *Value(At(index));
        T* Value(uint entry) => (T*)(c->image + entry + Skip);

        public bool ContainsKey(ReadOnlySpan<byte> key) {
            XSorted.Find(XCtl.Head(c, o, v), EntrySize, key, out bool found);
            return found;
        }
        public bool TryGetValue(ReadOnlySpan<byte> key, out T value) {
            uint h = XCtl.Offset(c, o, v);
            int i = (int)XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            value = found ? *Value(XSorted.Element(c, h, EntrySize, i)) : default;
            return found;
        }
        // Throws KeyNotFoundException when the key is missing.
        public T this[ReadOnlySpan<byte> key] {
            get {
                if (!TryGetValue(key, out T value)) XThrow.Key();
                return value;
            }
        }
        // Adds the key, or changes its value.
        public void Set(ReadOnlySpan<byte> key, T value) => *Value(XSorted.Make(c, Type, XCtl.Offset(c, o, v), EntrySize, key, out _)) = value;
        public bool Remove(ReadOnlySpan<byte> key) {
            uint h = XCtl.Offset(c, o, v), i = XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            if (found) XCtl.Remove(c, Type, h, i);
            return found;
        }
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));

        public bool ContainsKey(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return ContainsKey(utf8.Bytes);
        }
        public bool TryGetValue(string key, out T value) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return TryGetValue(utf8.Bytes, out value);
        }
        public void Set(string key, T value) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            Set(utf8.Bytes, value);
        }
        public bool Remove(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Remove(utf8.Bytes);
        }
        public T this[string key] {
            get {
                if (!TryGetValue(key, out T value)) XThrow.Key();
                return value;
            }
        }

        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            XStringMap<T> map;
            int index;
            internal Enumerator(XStringMap<T> map) { this.map = map; index = -1; }
            public KeyValuePair<XKeyString, T> Current => new KeyValuePair<XKeyString, T>(map.KeyAt(index), map.ValueAt(index));
            public bool MoveNext() {
                map = XCtl.Now(map, map.c, map.o, map.v);
                return ++index < XCtl.Size(map.c, map.o);
            }
        }
    }

    // String keys, values with strings or containers.
    public readonly unsafe struct XStringMapOf<V> : IXView<XStringMapOf<V>>, IXList, IXMapLayout where V : struct, IXView<V> {
        // The C++ entry {key, value}.
        static int Skip { [MethodImpl(XT.Inline)] get => XSorted.Up(sizeof(XHead), default(V).Align); }
        static int EntrySize {
            [MethodImpl(XT.Inline)]
            get => XSorted.Up(Skip + default(V).Stride, Math.Max(4, default(V).Align));
        }
        static class Table {
            internal static readonly XTypeRef Type = XT.MapOf(XT.String, default(V).Type, EntrySize, Skip);
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XStringMapOf(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XStringMapOf<V> IXView<XStringMapOf<V>>.At(XCtl* c, uint offset, uint version) => new XStringMapOf<V>(c, offset, version);
        int IXView<XStringMapOf<V>>.Stride => sizeof(XHead);
        int IXView<XStringMapOf<V>>.Align => 4;
        XTypeRef IXView<XStringMapOf<V>>.Type => Table.Type;
        int IXMapLayout.EntrySize => EntrySize;
        int IXMapLayout.ValueAt => Skip;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }
        uint At(int index) => XSorted.Element(c, XCtl.Offset(c, o, v), EntrySize, index);
        public XKeyString KeyAt(int index) => new XKeyString(c, At(index), c->version);
        public V ValueAt(int index) => Value(At(index));
        V Value(uint entry) => default(V).At(c, entry + (uint)Skip, c->version);

        public bool ContainsKey(ReadOnlySpan<byte> key) {
            XSorted.Find(XCtl.Head(c, o, v), EntrySize, key, out bool found);
            return found;
        }
        public bool TryGetValue(ReadOnlySpan<byte> key, out V value) {
            uint h = XCtl.Offset(c, o, v);
            int i = (int)XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            value = found ? Value(XSorted.Element(c, h, EntrySize, i)) : default(V).At(XCtl.Nothing, 0, 0);
            return found;
        }
        // Throws KeyNotFoundException when the key is missing.
        public V this[ReadOnlySpan<byte> key] {
            get {
                if (!TryGetValue(key, out V value)) XThrow.Key();
                return value;
            }
        }
        // The value of this key; a new empty one when it is missing.
        public V GetOrAdd(ReadOnlySpan<byte> key) => Value(XSorted.Make(c, Type, XCtl.Offset(c, o, v), EntrySize, key, out _));
        public bool Remove(ReadOnlySpan<byte> key) {
            uint h = XCtl.Offset(c, o, v), i = XSorted.Find((XHead*)(c->image + h), EntrySize, key, out bool found);
            if (found) XCtl.Remove(c, Type, h, i);
            return found;
        }
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));

        public bool ContainsKey(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return ContainsKey(utf8.Bytes);
        }
        public bool TryGetValue(string key, out V value) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return TryGetValue(utf8.Bytes, out value);
        }
        public V GetOrAdd(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return GetOrAdd(utf8.Bytes);
        }
        public bool Remove(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Remove(utf8.Bytes);
        }
        public V this[string key] {
            get {
                if (!TryGetValue(key, out V value)) XThrow.Key();
                return value;
            }
        }

        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            XStringMapOf<V> map;
            int index;
            internal Enumerator(XStringMapOf<V> map) { this.map = map; index = -1; }
            public KeyValuePair<XKeyString, V> Current => new KeyValuePair<XKeyString, V>(map.KeyAt(index), map.ValueAt(index));
            public bool MoveNext() {
                map = XCtl.Now(map, map.c, map.o, map.v);
                return ++index < XCtl.Size(map.c, map.o);
            }
        }
    }
}
