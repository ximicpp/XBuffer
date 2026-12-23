using System;
using System.Collections;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // XVector<T> of numbers, enums and plain structs. Elements are read by
    // value; Set writes one, Span reads and writes many at once.
    public readonly unsafe struct XVector<T> : IXView<XVector<T>> where T : unmanaged {
        static class Table {
            internal static readonly XTypeRef Type = XT.Vector(XT.Element<T>());
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XVector(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XVector<T> IXView<XVector<T>>.At(XCtl* c, uint offset, uint version) => new XVector<T>(c, offset, version);
        int IXView<XVector<T>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XVector<T>>.Align => 4;
        XTypeRef IXView<XVector<T>>.Type => Table.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }

        // The elements in the buffer: valid until the buffer changes.
        public Span<T> Span {
            [MethodImpl(XT.Inline)]
            get {
                var h = XCtl.Head(c, o, v);
                return new Span<T>((byte*)h + h->delta, (int)h->size);
            }
        }

        public T this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                var h = XCtl.Head(c, o, v);
                if ((uint)index >= h->size) XThrow.Index();
                return ((T*)((byte*)h + h->delta))[index];
            }
        }

        [MethodImpl(XT.Inline)]
        public void Set(int index, T value) {
            var h = XCtl.Head(c, o, v);
            if ((uint)index >= h->size) XThrow.Index();
            ((T*)((byte*)h + h->delta))[index] = value;
        }

        [MethodImpl(XT.Inline)]
        public void Add(T value) {
            var h = XCtl.Head(c, o, v);
            uint count = h->size;
            if (count == h->capacity) {
                AddGrown(value);
                return;
            }
            // With room in the block the core would do the same: zeros first,
            // because the assignment may leave padding as it is.
            T* at = (T*)((byte*)h + h->delta) + count;
            new Span<byte>(at, sizeof(T)).Clear();
            *at = value;
            h->size = count + 1;
        }
        [MethodImpl(MethodImplOptions.NoInlining)]
        void AddGrown(T value) {
            uint h = XCtl.Offset(c, o, v);
            uint at = XCtl.Open(c, Type, h, ((XHead*)(c->image + h))->size);
            *(T*)(c->image + at) = value;
        }
        public void Insert(int index, T value) {
            uint at = XCtl.Open(c, Type, XCtl.Offset(c, o, v), (uint)index);
            *(T*)(c->image + at) = value;
        }
        public void RemoveAt(int index) => XCtl.Remove(c, Type, XCtl.Offset(c, o, v), (uint)index);
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));
        public void Reserve(int capacity) => XCtl.Reserve(c, Type, XCtl.Offset(c, o, v), capacity);

        // The whole content at once; `values` may lie in this buffer.
        public void Assign(ReadOnlySpan<T> values) {
            fixed (T* p = values) XCtl.Assign(c, Type, XCtl.Offset(c, o, v), p, values.Length);
        }

        public Enumerator GetEnumerator() => new Enumerator(this);

        // Looks at the vector again at each step, so the loop may change it.
        public struct Enumerator {
            readonly XVector<T> vector;
            int next;
            internal Enumerator(XVector<T> vector) { this.vector = vector; next = 0; Current = default; }
            public T Current { [MethodImpl(XT.Inline)] get; private set; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                var h = XCtl.Head(vector.c, vector.o, vector.v);
                if ((uint)next >= h->size) return false;
                Current = ((T*)((byte*)h + h->delta))[next++];
                return true;
            }
        }
    }

    // XVector<T> of strings, containers, and records that hold them. Elements
    // are views; Add and Insert return the new element, empty.
    public readonly unsafe struct XVectorOf<V> : IXView<XVectorOf<V>> where V : struct, IXView<V> {
        static class Table {
            internal static readonly XTypeRef Type = XT.Vector(default(V).Type);
        }
        static XType* Type => Table.Type.P;

        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XVectorOf(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XVectorOf<V> IXView<XVectorOf<V>>.At(XCtl* c, uint offset, uint version) => new XVectorOf<V>(c, offset, version);
        int IXView<XVectorOf<V>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XVectorOf<V>>.Align => 4;
        XTypeRef IXView<XVectorOf<V>>.Type => Table.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)XCtl.Head(c, o, v)->size; }

        public V this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                uint at = XCtl.Offset(c, o, v);
                var h = (XHead*)(c->image + at);
                if ((uint)index >= h->size) XThrow.Index();
                return default(V).At(c, at + (uint)(h->delta + index * default(V).Stride), c->version);
            }
        }

        public V Add() {
            uint h = XCtl.Offset(c, o, v);
            return New(XCtl.Open(c, Type, h, ((XHead*)(c->image + h))->size));
        }
        public V Insert(int index) => New(XCtl.Open(c, Type, XCtl.Offset(c, o, v), (uint)index));
        V New(uint at) => default(V).At(c, at, c->version);
        public void RemoveAt(int index) => XCtl.Remove(c, Type, XCtl.Offset(c, o, v), (uint)index);
        public void Clear() => XCtl.Clear(c, Type, XCtl.Offset(c, o, v));
        public void Reserve(int capacity) => XCtl.Reserve(c, Type, XCtl.Offset(c, o, v), capacity);

        public Enumerator GetEnumerator() => new Enumerator(c, XCtl.Offset(c, o, v));

        // Visits the elements that were there when the loop began, wherever
        // they have moved to; Current throws for one that was removed since.
        public struct Enumerator {
            readonly XCtl* c;
            readonly uint end, v;
            uint at;
            [MethodImpl(XT.Inline)]
            internal Enumerator(XCtl* c, uint head) {
                var h = (XHead*)(c->image + head);
                this.c = c;
                v = c->version;
                at = head + (uint)(h->delta - default(V).Stride);
                end = at + (uint)((int)h->size * default(V).Stride);
            }
            public V Current { [MethodImpl(XT.Inline)] get => default(V).At(c, at, v); }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                if (at == end) return false;
                at += (uint)default(V).Stride;
                return true;
            }
        }
    }

    // A C++ array of values without containers that is a member of a record.
    public readonly unsafe struct XArray<T> where T : unmanaged {
        readonly XCtl* c;
        readonly uint o, v;
        readonly int length;
        [MethodImpl(XT.Inline)]
        public XArray(XCtl* c, uint offset, uint version, int length) {
            this.c = c;
            o = offset;
            v = version;
            this.length = length;
        }
        public int Length => length;
        // The elements in the buffer: valid until the buffer changes.
        public Span<T> Span { [MethodImpl(XT.Inline)] get => new Span<T>(XCtl.At(c, o, v), length); }
        public T this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                if ((uint)index >= (uint)length) XThrow.Index();
                return ((T*)XCtl.At(c, o, v))[index];
            }
        }
        [MethodImpl(XT.Inline)]
        public void Set(int index, T value) {
            if ((uint)index >= (uint)length) XThrow.Index();
            ((T*)XCtl.At(c, o, v))[index] = value;
        }
        public Span<T>.Enumerator GetEnumerator() => Span.GetEnumerator();
    }

    // A C++ array of strings, containers, or records that hold them.
    public readonly unsafe struct XArrayOf<V> where V : struct, IXView<V> {
        readonly XCtl* c;
        readonly uint o, v;
        readonly int length;
        [MethodImpl(XT.Inline)]
        public XArrayOf(XCtl* c, uint offset, uint version, int length) {
            this.c = c;
            o = offset;
            v = version;
            this.length = length;
        }
        public int Length => length;
        public V this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                if ((uint)index >= (uint)length) XThrow.Index();
                return default(V).At(c, o + (uint)(index * default(V).Stride), v);
            }
        }
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XArrayOf<V> array;
            int index;
            internal Enumerator(XArrayOf<V> array) { this.array = array; index = -1; }
            public V Current => array[index];
            public bool MoveNext() => ++index < array.length;
        }
    }
}
