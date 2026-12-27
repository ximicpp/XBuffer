using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

// XMap: entries in the order of their keys. A map is read and written by key, or by index in key order;
// `foreach (var (key, value) in map)` visits it. Values that are views are valid until this map gets or loses entries.
namespace XBufferNet {
    // Integer or enum keys, values without containers.
    public readonly unsafe struct XMap<K, T> : IXView<XMap<K, T>> where K : unmanaged where T : unmanaged {
        struct Pair {
            public K key;
            public T value;
        }
        static int EntrySize { [MethodImpl(XT.Inline)] get => sizeof(Pair); }
        static int Skip { [MethodImpl(XT.Inline)] get { Pair e; return (int)((byte*)&e.value - (byte*)&e); } }
        static class Made {
            internal static readonly XMapType Map = XMapType.Of<K>(XType<T>.Ref, EntrySize, Skip);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XMap(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XMap<K, T> IXView<XMap<K, T>>.At(XCtl* c, byte* place, uint version) => new XMap<K, T>(c, place, version);
        int IXView<XMap<K, T>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XMap<K, T>>.Align { [MethodImpl(XT.Inline)] get => 4; }
        XTypeRef IXView<XMap<K, T>>.Type => Made.Map.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHead*)XCtl.Read(c, p, v))->size; }

        // By index, in the order of the keys.
        public K KeyAt(int index) => *(K*)Entry(index);
        public T ValueAt(int index) => Value(Entry(index));
        public void RemoveAt(int index) {
            byte* head = XCtl.Write(c, p, v);
            Native.xc_erase_entry(c, Made.Map.Type.P, head, (uint)XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        byte* Entry(int index) {
            byte* head = XCtl.Read(c, p, v);
            return Sorted(head).Entry(XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        static XSorted Sorted(byte* head) => new XSorted(head, EntrySize, 0);
        [MethodImpl(XT.Inline)]
        T Value(byte* entry) => *(T*)(entry + Skip);

        public bool ContainsKey(K key) {
            Sorted(XCtl.Read(c, p, v)).Find(key, out bool found);
            return found;
        }
        public bool TryGetValue(K key, out T value) {
            XSorted entries = Sorted(XCtl.Read(c, p, v));
            int index = entries.Find(key, out bool found);
            value = found ? Value(entries.Entry(index)) : default;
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
        public void Set(K key, T value) {
            byte* head = XCtl.Write(c, p, v);
            XSorted entries = Sorted(head);
            int index = entries.Find(key, out bool found);
            XT.Put((found ? entries.Entry(index) : XMaps.Insert(c, Made.Map, head, index, key)) + Skip, value);
        }
        public bool Remove(K key) {
            byte* head = XCtl.Write(c, p, v);
            int index = Sorted(head).Find(key, out bool found);
            return XMaps.Remove(c, Made.Map, head, index, found);
        }
        public void Reserve(int count) => XList.Reserve(c, Made.Map.Type.P, XCtl.Write(c, p, v), count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.Type.P, XCtl.Write(c, p, v));

        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XMap<K, T> map;
            int index;
            internal Enumerator(XMap<K, T> map) { this.map = map; index = -1; }
            public KeyValuePair<K, T> Current {
                [MethodImpl(XT.Inline)]
                get {
                    byte* entry = map.Entry(index);
                    return new KeyValuePair<K, T>(*(K*)entry, map.Value(entry));
                }
            }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }

    // Integer or enum keys, values with strings or containers.
    public readonly unsafe struct XMapOf<K, V> : IXView<XMapOf<K, V>> where K : unmanaged where V : struct, IXView<V> {
        static int Skip { [MethodImpl(XT.Inline)] get => XT.Up(sizeof(K), default(V).Align); }
        static int EntrySize {
            [MethodImpl(XT.Inline)]
            get => XT.Up(Skip + default(V).Stride, Math.Max(sizeof(K), default(V).Align));
        }
        static class Made {
            internal static readonly XMapType Map = XMapType.Of<K>(default(V).Type, EntrySize, Skip);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XMapOf(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XMapOf<K, V> IXView<XMapOf<K, V>>.At(XCtl* c, byte* place, uint version) => new XMapOf<K, V>(c, place, version);
        int IXView<XMapOf<K, V>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XMapOf<K, V>>.Align { [MethodImpl(XT.Inline)] get => 4; }
        XTypeRef IXView<XMapOf<K, V>>.Type => Made.Map.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHead*)XCtl.Read(c, p, v))->size; }

        // By index, in the order of the keys.
        public K KeyAt(int index) => *(K*)Entry(index);
        public V ValueAt(int index) => Value(Entry(index));
        public void RemoveAt(int index) {
            byte* head = XCtl.Write(c, p, v);
            Native.xc_erase_entry(c, Made.Map.Type.P, head, (uint)XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        byte* Entry(int index) {
            byte* head = XCtl.Read(c, p, v);
            return Sorted(head).Entry(XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        static XSorted Sorted(byte* head) => new XSorted(head, EntrySize, Made.Map.Signpost);
        [MethodImpl(XT.Inline)]
        V Value(byte* entry) => default(V).At(c, entry + Skip, c->version);

        public bool ContainsKey(K key) {
            Sorted(XCtl.Read(c, p, v)).Find(key, out bool found);
            return found;
        }
        public bool TryGetValue(K key, out V value) {
            XSorted entries = Sorted(XCtl.Read(c, p, v));
            int index = entries.Find(key, out bool found);
            value = found ? Value(entries.Entry(index)) : default(V).At(XCtl.Nothing, null, 0);
            return found;
        }
        // Throws KeyNotFoundException when the key is missing.
        public V this[K key] {
            get {
                if (!TryGetValue(key, out V value)) XThrow.Key();
                return value;
            }
        }
        // The value of this key; a new one, as C++ starts it, when it is missing.
        public V GetOrAdd(K key) {
            byte* head = XCtl.Write(c, p, v);
            XSorted entries = Sorted(head);
            int index = entries.Find(key, out bool found);
            return Value(found ? entries.Entry(index) : XMaps.Insert(c, Made.Map, head, index, key));
        }
        public bool Remove(K key) {
            byte* head = XCtl.Write(c, p, v);
            int index = Sorted(head).Find(key, out bool found);
            return XMaps.Remove(c, Made.Map, head, index, found);
        }
        public void Reserve(int count) => XList.Reserve(c, Made.Map.Type.P, XCtl.Write(c, p, v), count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.Type.P, XCtl.Write(c, p, v));

        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XMapOf<K, V> map;
            int index;
            internal Enumerator(XMapOf<K, V> map) { this.map = map; index = -1; }
            public KeyValuePair<K, V> Current {
                [MethodImpl(XT.Inline)]
                get {
                    byte* entry = map.Entry(index);
                    return new KeyValuePair<K, V>(*(K*)entry, map.Value(entry));
                }
            }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }

    // String keys, values without containers.
    public readonly unsafe struct XStringMap<T> : IXView<XStringMap<T>> where T : unmanaged {
        struct Pair {
            public XHead key;
            public T value;
        }
        static int EntrySize { [MethodImpl(XT.Inline)] get => sizeof(Pair); }
        static int Skip { [MethodImpl(XT.Inline)] get { Pair e; return (int)((byte*)&e.value - (byte*)&e); } }
        static class Made {
            internal static readonly XMapType Map = new XMapType(XT.String, XType<T>.Ref, EntrySize, Skip);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XStringMap(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XStringMap<T> IXView<XStringMap<T>>.At(XCtl* c, byte* place, uint version) => new XStringMap<T>(c, place, version);
        int IXView<XStringMap<T>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XStringMap<T>>.Align { [MethodImpl(XT.Inline)] get => 4; }
        XTypeRef IXView<XStringMap<T>>.Type => Made.Map.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHead*)XCtl.Read(c, p, v))->size; }

        // By index, in the order of the keys.
        public XKeyString KeyAt(int index) => new XKeyString(c, Entry(index), c->version);
        public T ValueAt(int index) => Value(Entry(index));
        public void RemoveAt(int index) {
            byte* head = XCtl.Write(c, p, v);
            Native.xc_erase_entry(c, Made.Map.Type.P, head, (uint)XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        byte* Entry(int index) {
            byte* head = XCtl.Read(c, p, v);
            return Sorted(head).Entry(XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        static XSorted Sorted(byte* head) => new XSorted(head, EntrySize, 0);
        [MethodImpl(XT.Inline)]
        T Value(byte* entry) => *(T*)(entry + Skip);

        public bool ContainsKey(ReadOnlySpan<byte> key) {
            Sorted(XCtl.Read(c, p, v)).Find(key, out bool found);
            return found;
        }
        public bool TryGetValue(ReadOnlySpan<byte> key, out T value) {
            XSorted entries = Sorted(XCtl.Read(c, p, v));
            int index = entries.Find(key, out bool found);
            value = found ? Value(entries.Entry(index)) : default;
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
        public void Set(ReadOnlySpan<byte> key, T value) {
            byte* head = XCtl.Write(c, p, v);
            XSorted entries = Sorted(head);
            int index = entries.Find(key, out bool found);
            XT.Put((found ? entries.Entry(index) : XMaps.Insert(c, Made.Map, head, index, key)) + Skip, value);
        }
        public bool Remove(ReadOnlySpan<byte> key) {
            byte* head = XCtl.Write(c, p, v);
            int index = Sorted(head).Find(key, out bool found);
            return XMaps.Remove(c, Made.Map, head, index, found);
        }
        public void Reserve(int count) => XList.Reserve(c, Made.Map.Type.P, XCtl.Write(c, p, v), count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.Type.P, XCtl.Write(c, p, v));

        public bool ContainsKey(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return ContainsKey(utf8.Bytes);
        }
        public bool TryGetValue(string key, out T value) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return TryGetValue(utf8.Bytes, out value);
        }
        public T this[string key] {
            get {
                if (!TryGetValue(key, out T value)) XThrow.Key();
                return value;
            }
        }
        public void Set(string key, T value) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            Set(utf8.Bytes, value);
        }
        public bool Remove(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Remove(utf8.Bytes);
        }

        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XStringMap<T> map;
            int index;
            internal Enumerator(XStringMap<T> map) { this.map = map; index = -1; }
            public KeyValuePair<XKeyString, T> Current {
                [MethodImpl(XT.Inline)]
                get {
                    byte* entry = map.Entry(index);
                    return new KeyValuePair<XKeyString, T>(new XKeyString(map.c, entry, map.c->version), map.Value(entry));
                }
            }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }

    // String keys, values with strings or containers.
    public readonly unsafe struct XStringMapOf<V> : IXView<XStringMapOf<V>> where V : struct, IXView<V> {
        static int Skip { [MethodImpl(XT.Inline)] get => XT.Up(sizeof(XHead), default(V).Align); }
        static int EntrySize {
            [MethodImpl(XT.Inline)]
            get => XT.Up(Skip + default(V).Stride, Math.Max(4, default(V).Align));
        }
        static class Made {
            internal static readonly XMapType Map = new XMapType(XT.String, default(V).Type, EntrySize, Skip);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XStringMapOf(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XStringMapOf<V> IXView<XStringMapOf<V>>.At(XCtl* c, byte* place, uint version) => new XStringMapOf<V>(c, place, version);
        int IXView<XStringMapOf<V>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XStringMapOf<V>>.Align { [MethodImpl(XT.Inline)] get => 4; }
        XTypeRef IXView<XStringMapOf<V>>.Type => Made.Map.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHead*)XCtl.Read(c, p, v))->size; }

        // By index, in the order of the keys.
        public XKeyString KeyAt(int index) => new XKeyString(c, Entry(index), c->version);
        public V ValueAt(int index) => Value(Entry(index));
        public void RemoveAt(int index) {
            byte* head = XCtl.Write(c, p, v);
            Native.xc_erase_entry(c, Made.Map.Type.P, head, (uint)XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        byte* Entry(int index) {
            byte* head = XCtl.Read(c, p, v);
            return Sorted(head).Entry(XMaps.Checked(head, index));
        }
        [MethodImpl(XT.Inline)]
        static XSorted Sorted(byte* head) => new XSorted(head, EntrySize, Made.Map.Signpost);
        [MethodImpl(XT.Inline)]
        V Value(byte* entry) => default(V).At(c, entry + Skip, c->version);

        public bool ContainsKey(ReadOnlySpan<byte> key) {
            Sorted(XCtl.Read(c, p, v)).Find(key, out bool found);
            return found;
        }
        public bool TryGetValue(ReadOnlySpan<byte> key, out V value) {
            XSorted entries = Sorted(XCtl.Read(c, p, v));
            int index = entries.Find(key, out bool found);
            value = found ? Value(entries.Entry(index)) : default(V).At(XCtl.Nothing, null, 0);
            return found;
        }
        // Throws KeyNotFoundException when the key is missing.
        public V this[ReadOnlySpan<byte> key] {
            get {
                if (!TryGetValue(key, out V value)) XThrow.Key();
                return value;
            }
        }
        // The value of this key; a new one, as C++ starts it, when it is missing.
        public V GetOrAdd(ReadOnlySpan<byte> key) {
            byte* head = XCtl.Write(c, p, v);
            XSorted entries = Sorted(head);
            int index = entries.Find(key, out bool found);
            return Value(found ? entries.Entry(index) : XMaps.Insert(c, Made.Map, head, index, key));
        }
        public bool Remove(ReadOnlySpan<byte> key) {
            byte* head = XCtl.Write(c, p, v);
            int index = Sorted(head).Find(key, out bool found);
            return XMaps.Remove(c, Made.Map, head, index, found);
        }
        public void Reserve(int count) => XList.Reserve(c, Made.Map.Type.P, XCtl.Write(c, p, v), count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.Type.P, XCtl.Write(c, p, v));

        public bool ContainsKey(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return ContainsKey(utf8.Bytes);
        }
        public bool TryGetValue(string key, out V value) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return TryGetValue(utf8.Bytes, out value);
        }
        public V this[string key] {
            get {
                if (!TryGetValue(key, out V value)) XThrow.Key();
                return value;
            }
        }
        public V GetOrAdd(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return GetOrAdd(utf8.Bytes);
        }
        public bool Remove(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Remove(utf8.Bytes);
        }

        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XStringMapOf<V> map;
            int index;
            internal Enumerator(XStringMapOf<V> map) { this.map = map; index = -1; }
            public KeyValuePair<XKeyString, V> Current {
                [MethodImpl(XT.Inline)]
                get {
                    byte* entry = map.Entry(index);
                    return new KeyValuePair<XKeyString, V>(new XKeyString(map.c, entry, map.c->version), map.Value(entry));
                }
            }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }
}
