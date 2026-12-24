using System;
using System.Collections;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // XVector<T> of numbers, enums and plain structs. Elements are read by
    // value; Set writes one, Span reads and writes many at once.
    public readonly unsafe struct XVector<T> : IXView<XVector<T>>, IXList where T : unmanaged {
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
            XVector<T> vector;
            int next;
            internal Enumerator(XVector<T> vector) { this.vector = vector; next = 0; Current = default; }
            public T Current { [MethodImpl(XT.Inline)] get; private set; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                vector = XCtl.Now(vector, vector.c, vector.o, vector.v);
                var h = (XHead*)(vector.c->image + vector.o);
                if ((uint)next >= h->size) return false;
                Current = ((T*)((byte*)h + h->delta))[next++];
                return true;
            }
        }
    }

    // XVector<T> of strings, containers, and records that hold them. Elements
    // are views; Add and Insert return the new element, empty.
    public readonly unsafe struct XVectorOf<V> : IXView<XVectorOf<V>>, IXList where V : struct, IXView<V> {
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
            // The run: the element of this step and those up to `last`, which
            // lie side by side at version `v`. `last` is one more when other
            // elements follow the run.
            uint at, last, v;
            // The elements after the run, as they lay when the loop began. Only
            // Renewed reads these: a field that MoveNext reads takes a register
            // through the whole loop (on arm64 two more made it 25% slower).
            uint rest;
            readonly uint end, began;
            [MethodImpl(XT.Inline)]
            internal Enumerator(XCtl* c, uint head) {
                var h = (XHead*)(c->image + head);
                this.c = c;
                v = began = c->version;
                at = head + (uint)(h->delta - default(V).Stride);
                last = at + (uint)((int)h->size * default(V).Stride);
                rest = end = last + (uint)default(V).Stride;
            }
            public V Current { [MethodImpl(XT.Inline)] get => default(V).At(c, at, v); }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                if (c->version != v || last - at <= 1) {
                    if (at == last) return false;
                    this = Renewed(this);
                }
                at += (uint)default(V).Stride;
                return true;
            }

            // The next run, as it lies now.
            [MethodImpl(MethodImplOptions.NoInlining)]
            static Enumerator Renewed(Enumerator e) {
                if (e.rest != e.end) --e.last;
                uint left = e.last - e.at, stride = (uint)default(V).Stride;
                e.rest -= left;     // with what is left of the run before
                uint run = left == 0 ? 0 : Follow(ref e, e.at + stride, e.v, left);
                if (run == 0 && e.rest != e.end) run = Follow(ref e, e.rest, e.began, e.end - e.rest);
                if (run == 0 && e.rest != e.end) {
                    // This element is gone: a view of the time when it was there tells why.
                    run = stride;
                    e.v = e.began;
                    e.last = e.rest;
                    e.at = e.rest - stride;
                }
                e.rest += run;
                if (e.rest != e.end) ++e.last;
                return e;
            }
            // How much of `bytes` from `offset` on at `version` is a run now; 0: the first element is gone.
            static uint Follow(ref Enumerator e, uint offset, uint version, uint bytes) {
                uint first = Native.xc_follow_run(e.c, offset, version, &bytes);
                if (first >= XCtl.Removed) return 0;
                e.v = e.c->version;
                e.at = first - (uint)default(V).Stride;
                e.last = e.at + bytes;
                return bytes;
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
        public Enumerator GetEnumerator() => new Enumerator(this);

        // Looks at the array again at each step, so the loop may change the buffer.
        public struct Enumerator {
            readonly XCtl* c;
            uint o, v;
            readonly int length;
            int next;
            internal Enumerator(XArray<T> array) {
                c = array.c;
                o = array.o;
                v = array.v;
                length = array.length;
                next = 0;
                Current = default;
            }
            public T Current { [MethodImpl(XT.Inline)] get; private set; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                if (next == length) return false;
                if (c->version != v) {
                    o = XCtl.Offset(c, o, v);
                    v = c->version;
                }
                Current = ((T*)(c->image + o))[next++];
                return true;
            }
        }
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
