using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

// XMap: entries in the order of their keys. A map is read and written by key, or by index in key order;
// `foreach (var (key, value) in map)` visits it. Values that are views are valid until this map gets or loses entries, and so are
// references to values: `map[key] += 1`, `map.GetOrAdd(key) += 1`.
namespace XBufferNet {
    // An entry in a loop: `foreach (var entry in map) entry.Value += 1`.
    public readonly ref struct XEntry<K, T> {
        public readonly K Key;
        public readonly ref T Value;
        [MethodImpl(XT.Inline)]
        internal XEntry(K key, ref T value) { Key = key; Value = ref value; }
        [MethodImpl(XT.Inline)]
        public void Deconstruct(out K key, out T value) { key = Key; value = Value; }
    }

    // Keys are integers, enums or records of them; values have no containers and no XOptional.
    public readonly unsafe struct XMap<K, T> : IXView<XMap<K, T>> where K : unmanaged where T : unmanaged {
        static class Made {
            internal static readonly XMapType Map = new(XT.Key<K>(), XType<T>.Ref, sizeof(T));
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XMap(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XMap<K, T> IXView<XMap<K, T>>.At(XCtl* c, byte* place, uint number) => new XMap<K, T>(c, place, number);
        static int IXView<XMap<K, T>>.Stride => sizeof(XHandle);
        static int IXView<XMap<K, T>>.Align => 4;
        static XTypeRef IXView<XMap<K, T>>.Type => Made.Map.Type;

        byte* Handle { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(XHandle)); }
        [MethodImpl(XT.Inline)]
        ref T Value(byte* value) {
            XCtl.Now(c, value, sizeof(T));
            return ref *(T*)value;
        }

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHandle*)Handle)->size; }

        // By index, in the order of the keys.
        public K KeyAt(int index) => *(K*)Entries(index).Key(index, sizeof(K));
        public ref T ValueAt(int index) => ref Value(Entries(index).Value(index, sizeof(T)));
        public void RemoveAt(int index) => XMaps.RemoveAt(c, Made.Map, Handle, index);

        public bool ContainsKey(K key) => XMaps.Find(c, Made.Map, Handle, key, sizeof(T), out _) != null;
        public bool TryGetValue(K key, out T value) {
            byte* found = XMaps.Find(c, Made.Map, Handle, key, sizeof(T), out _);
            value = found != null ? *(T*)found : default;
            return found != null;
        }
        // Throws KeyNotFoundException when the key is missing.
        public ref T this[K key] {
            get {
                byte* found = XMaps.Find(c, Made.Map, Handle, key, sizeof(T), out _);
                if (found == null) XThrow.Key();
                return ref Value(found);
            }
        }
        // The value of this key; a new one, as C++ starts it, when it is missing.
        public ref T GetOrAdd(K key) => ref Value(XMaps.GetOrAdd(c, Made.Map, Handle, key, sizeof(T)));
        public void Set(K key, T value) => GetOrAdd(key) = value;
        public bool Remove(K key) => XMaps.Remove(c, Made.Map, Handle, key, sizeof(T));
        public void Reserve(int count) => XList.Reserve(c, Made.Map.P, Handle, count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.P, Handle);

        [MethodImpl(XT.Inline)]
        XEntries Entries(int index) => XMaps.Entries(c, Made.Map, Handle, index, sizeof(K));
        [MethodImpl(XT.Inline)]
        XEntry<K, T> EntryAt(int index) {
            XEntries entries = Entries(index);
            return new(*(K*)entries.Key(index, sizeof(K)), ref Value(entries.Value(index, sizeof(T))));
        }
        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XMap<K, T> map;
            int index;
            internal Enumerator(XMap<K, T> map) { this.map = map; index = -1; }
            public readonly XEntry<K, T> Current { [MethodImpl(XT.Inline)] get => map.EntryAt(index); }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }

    // The same keys, and any other value.
    public readonly unsafe struct XMapOf<K, V> : IXView<XMapOf<K, V>> where K : unmanaged where V : struct, IXView<V> {
        static class Made {
            internal static readonly XMapType Map = new(XT.Key<K>(), V.Type, V.Stride);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XMapOf(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XMapOf<K, V> IXView<XMapOf<K, V>>.At(XCtl* c, byte* place, uint number) => new XMapOf<K, V>(c, place, number);
        static int IXView<XMapOf<K, V>>.Stride => sizeof(XHandle);
        static int IXView<XMapOf<K, V>>.Align => 4;
        static XTypeRef IXView<XMapOf<K, V>>.Type => Made.Map.Type;

        byte* Handle { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(XHandle)); }
        [MethodImpl(XT.Inline)]
        V Value(byte* value) => V.At(c, value, XCtl.Now(c, value, 1));

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHandle*)Handle)->size; }

        // By index, in the order of the keys.
        public K KeyAt(int index) => *(K*)Entries(index).Key(index, sizeof(K));
        public V ValueAt(int index) => Value(Entries(index).Value(index, V.Stride));
        public void RemoveAt(int index) => XMaps.RemoveAt(c, Made.Map, Handle, index);

        public bool ContainsKey(K key) => XMaps.Find(c, Made.Map, Handle, key, V.Stride, out _) != null;
        public bool TryGetValue(K key, out V value) {
            byte* found = XMaps.Find(c, Made.Map, Handle, key, V.Stride, out _);
            value = found != null ? Value(found) : V.At(XCtl.Nothing, null, 0);
            return found != null;
        }
        // Throws KeyNotFoundException when the key is missing.
        public V this[K key] {
            get {
                byte* found = XMaps.Find(c, Made.Map, Handle, key, V.Stride, out _);
                if (found == null) XThrow.Key();
                return Value(found);
            }
        }
        // The value of this key; a new one, as C++ starts it, when it is missing.
        public V GetOrAdd(K key) => Value(XMaps.GetOrAdd(c, Made.Map, Handle, key, V.Stride));
        public bool Remove(K key) => XMaps.Remove(c, Made.Map, Handle, key, V.Stride);
        public void Reserve(int count) => XList.Reserve(c, Made.Map.P, Handle, count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.P, Handle);

        [MethodImpl(XT.Inline)]
        XEntries Entries(int index) => XMaps.Entries(c, Made.Map, Handle, index, sizeof(K));
        [MethodImpl(XT.Inline)]
        KeyValuePair<K, V> EntryAt(int index) {
            XEntries entries = Entries(index);
            return new(*(K*)entries.Key(index, sizeof(K)), Value(entries.Value(index, V.Stride)));
        }
        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XMapOf<K, V> map;
            int index;
            internal Enumerator(XMapOf<K, V> map) { this.map = map; index = -1; }
            public readonly KeyValuePair<K, V> Current { [MethodImpl(XT.Inline)] get => map.EntryAt(index); }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }

    // String keys, values without containers and XOptional.
    public readonly unsafe struct XStringMap<T> : IXView<XStringMap<T>> where T : unmanaged {
        static class Made {
            internal static readonly XMapType Map = new(XT.String, XType<T>.Ref, sizeof(T));
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XStringMap(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XStringMap<T> IXView<XStringMap<T>>.At(XCtl* c, byte* place, uint number) => new XStringMap<T>(c, place, number);
        static int IXView<XStringMap<T>>.Stride => sizeof(XHandle);
        static int IXView<XStringMap<T>>.Align => 4;
        static XTypeRef IXView<XStringMap<T>>.Type => Made.Map.Type;

        [MethodImpl(XT.Inline)]
        XKeyString Key(byte* key) => new(c, key, XCtl.Now(c, key, 1));
        byte* Handle { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(XHandle)); }
        [MethodImpl(XT.Inline)]
        ref T Value(byte* value) {
            XCtl.Now(c, value, sizeof(T));
            return ref *(T*)value;
        }

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHandle*)Handle)->size; }

        // By index, in the order of the keys.
        public XKeyString KeyAt(int index) => Key(Entries(index).Key(index, sizeof(XHandle)));
        public ref T ValueAt(int index) => ref Value(Entries(index).Value(index, sizeof(T)));
        public void RemoveAt(int index) => XMaps.RemoveAt(c, Made.Map, Handle, index);

        public bool ContainsKey(ReadOnlySpan<byte> key) => XMaps.Find(c, Made.Map, Handle, key, sizeof(T), out _) != null;
        public bool TryGetValue(ReadOnlySpan<byte> key, out T value) {
            byte* found = XMaps.Find(c, Made.Map, Handle, key, sizeof(T), out _);
            value = found != null ? *(T*)found : default;
            return found != null;
        }
        // Throws KeyNotFoundException when the key is missing.
        public ref T this[scoped ReadOnlySpan<byte> key] {
            get {
                byte* found = XMaps.Find(c, Made.Map, Handle, key, sizeof(T), out _);
                if (found == null) XThrow.Key();
                return ref Value(found);
            }
        }
        // The value of this key; a new one, as C++ starts it, when it is missing.
        public ref T GetOrAdd(scoped ReadOnlySpan<byte> key) => ref Value(XMaps.GetOrAdd(c, Made.Map, Handle, key, sizeof(T)));
        public void Set(ReadOnlySpan<byte> key, T value) => GetOrAdd(key) = value;
        public bool Remove(ReadOnlySpan<byte> key) => XMaps.Remove(c, Made.Map, Handle, key, sizeof(T));
        public void Reserve(int count) => XList.Reserve(c, Made.Map.P, Handle, count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.P, Handle);

        public bool ContainsKey(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return ContainsKey(utf8.Bytes);
        }
        public bool TryGetValue(string key, out T value) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return TryGetValue(utf8.Bytes, out value);
        }
        public ref T this[string key] {
            get {
                using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
                return ref this[utf8.Bytes];
            }
        }
        public ref T GetOrAdd(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return ref GetOrAdd(utf8.Bytes);
        }
        public void Set(string key, T value) => GetOrAdd(key) = value;
        public bool Remove(string key) {
            using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
            return Remove(utf8.Bytes);
        }

        [MethodImpl(XT.Inline)]
        XEntries Entries(int index) => XMaps.Entries(c, Made.Map, Handle, index, sizeof(XHandle));
        [MethodImpl(XT.Inline)]
        XEntry<XKeyString, T> EntryAt(int index) {
            XEntries entries = Entries(index);
            return new(Key(entries.Key(index, sizeof(XHandle))), ref Value(entries.Value(index, sizeof(T))));
        }
        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XStringMap<T> map;
            int index;
            internal Enumerator(XStringMap<T> map) { this.map = map; index = -1; }
            public readonly XEntry<XKeyString, T> Current { [MethodImpl(XT.Inline)] get => map.EntryAt(index); }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }

    // String keys, and any other value.
    public readonly unsafe struct XStringMapOf<V> : IXView<XStringMapOf<V>> where V : struct, IXView<V> {
        static class Made {
            internal static readonly XMapType Map = new(XT.String, V.Type, V.Stride);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XStringMapOf(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XStringMapOf<V> IXView<XStringMapOf<V>>.At(XCtl* c, byte* place, uint number) => new XStringMapOf<V>(c, place, number);
        static int IXView<XStringMapOf<V>>.Stride => sizeof(XHandle);
        static int IXView<XStringMapOf<V>>.Align => 4;
        static XTypeRef IXView<XStringMapOf<V>>.Type => Made.Map.Type;

        [MethodImpl(XT.Inline)]
        XKeyString Key(byte* key) => new(c, key, XCtl.Now(c, key, 1));
        byte* Handle { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(XHandle)); }
        [MethodImpl(XT.Inline)]
        V Value(byte* value) => V.At(c, value, XCtl.Now(c, value, 1));

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHandle*)Handle)->size; }

        // By index, in the order of the keys.
        public XKeyString KeyAt(int index) => Key(Entries(index).Key(index, sizeof(XHandle)));
        public V ValueAt(int index) => Value(Entries(index).Value(index, V.Stride));
        public void RemoveAt(int index) => XMaps.RemoveAt(c, Made.Map, Handle, index);

        public bool ContainsKey(ReadOnlySpan<byte> key) => XMaps.Find(c, Made.Map, Handle, key, V.Stride, out _) != null;
        public bool TryGetValue(ReadOnlySpan<byte> key, out V value) {
            byte* found = XMaps.Find(c, Made.Map, Handle, key, V.Stride, out _);
            value = found != null ? Value(found) : V.At(XCtl.Nothing, null, 0);
            return found != null;
        }
        // Throws KeyNotFoundException when the key is missing.
        public V this[ReadOnlySpan<byte> key] {
            get {
                byte* found = XMaps.Find(c, Made.Map, Handle, key, V.Stride, out _);
                if (found == null) XThrow.Key();
                return Value(found);
            }
        }
        // The value of this key; a new one, as C++ starts it, when it is missing.
        public V GetOrAdd(ReadOnlySpan<byte> key) => Value(XMaps.GetOrAdd(c, Made.Map, Handle, key, V.Stride));
        public bool Remove(ReadOnlySpan<byte> key) => XMaps.Remove(c, Made.Map, Handle, key, V.Stride);
        public void Reserve(int count) => XList.Reserve(c, Made.Map.P, Handle, count);
        public void Clear() => Native.xc_clear_elements(c, Made.Map.P, Handle);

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
                using var utf8 = new XUtf8(key, stackalloc byte[XUtf8.OnStack]);
                return this[utf8.Bytes];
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

        [MethodImpl(XT.Inline)]
        XEntries Entries(int index) => XMaps.Entries(c, Made.Map, Handle, index, sizeof(XHandle));
        [MethodImpl(XT.Inline)]
        KeyValuePair<XKeyString, V> EntryAt(int index) {
            XEntries entries = Entries(index);
            return new(Key(entries.Key(index, sizeof(XHandle))), Value(entries.Value(index, V.Stride)));
        }
        // Looks at the map again at each step.
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XStringMapOf<V> map;
            int index;
            internal Enumerator(XStringMapOf<V> map) { this.map = map; index = -1; }
            public readonly KeyValuePair<XKeyString, V> Current { [MethodImpl(XT.Inline)] get => map.EntryAt(index); }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < map.Count;
        }
    }
}
