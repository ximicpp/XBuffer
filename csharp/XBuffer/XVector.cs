using System;
using System.Buffers;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // XVector<T> of numbers, enums and plain structs. Elements are read by value; Set writes one, EditSpan reads and writes
    // many at once.
    public readonly unsafe struct XVector<T> : IXView<XVector<T>> where T : unmanaged {
        static class Made {
            internal static readonly XTypeRef Type = XT.Vector(XType<T>.Ref);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XVector(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XVector<T> IXView<XVector<T>>.At(XCtl* c, byte* place, uint version) => new XVector<T>(c, place, version);
        int IXView<XVector<T>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XVector<T>>.Align { [MethodImpl(XT.Inline)] get => 4; }
        XTypeRef IXView<XVector<T>>.Type => Made.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHead*)XCtl.Read(c, p, v))->size; }

        // Both are valid until the buffer changes.
        public ReadOnlySpan<T> Span {
            [MethodImpl(XT.Inline)]
            get {
                byte* head = XCtl.Read(c, p, v);
                return new ReadOnlySpan<T>(XHead.Data(head), (int)((XHead*)head)->size);
            }
        }
        // Not for elements with an XOptional: what is written there is not cleaned.
        public Span<T> EditSpan {
            get {
                if (XType<T>.Optional) XThrow.NoSpan();
                byte* head = XCtl.Write(c, p, v);
                return new Span<T>(XHead.Data(head), (int)((XHead*)head)->size);
            }
        }

        public T this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                byte* head = XCtl.Read(c, p, v);
                if ((uint)index >= ((XHead*)head)->size) XThrow.Index();
                return ((T*)XHead.Data(head))[index];
            }
        }
        [MethodImpl(XT.Inline)]
        public void Set(int index, T value) {
            byte* head = XCtl.Write(c, p, v);
            if ((uint)index >= ((XHead*)head)->size) XThrow.Index();
            XT.Put((byte*)((T*)XHead.Data(head) + index), value);
        }

        [MethodImpl(XT.Inline)]
        public void Add(T value) {
            byte* head = XCtl.Write(c, p, v);
            uint count = ((XHead*)head)->size;
            if (!XHead.HasPlace(head, count)) {
                AddSlowly(value);
                return;
            }
            var at = (T*)XHead.Data(head) + count;
            if (sizeof(T) > 8) new Span<byte>(at, sizeof(T)).Clear();   // the assignment can leave padding as it is
            XT.Put((byte*)at, value);
            ((XHead*)head)->size = count + 1;
        }
        [MethodImpl(MethodImplOptions.NoInlining)]
        void AddSlowly(T value) => XT.Put(Native.xc_add(c, Made.Type.P, p), value);

        public void Insert(int index, T value) {
            byte* head = XCtl.Write(c, p, v);
            if ((uint)index > ((XHead*)head)->size) XThrow.Index();
            XT.Put(Native.xc_insert(c, Made.Type.P, head, (uint)index), value);
        }
        public void RemoveAt(int index) => RemoveRange(index, 1);
        public void RemoveRange(int index, int count) => XList.RemoveRange(c, Made.Type.P, XCtl.Write(c, p, v), index, count);
        // Removes the elements that `match` is true for, and returns how many. The others keep their order.
        public int RemoveAll(Predicate<T> match) {
            XCtl.Write(c, p, v);
            int count = Count;
            using var gone = new XMarks(count, stackalloc ulong[XMarks.OnStack]);
            for (int i = 0; i < count; ++i) {
                if (match(this[i])) gone.Add(i);
                if (Count != count) XThrow.ChangedByMatch();
            }
            return gone.Remove(c, Made.Type.P, p);
        }

        // Many at once; `values` may lie in this buffer.
        public void AddRange(ReadOnlySpan<T> values) {
            byte* head = XCtl.Write(c, p, v);
            uint before = ((XHead*)head)->size;
            fixed (T* from = values) Native.xc_append(c, Made.Type.P, head, from, (uint)values.Length);
            if (XType<T>.Optional) XT.Clean<T>((byte*)((T*)XHead.Data(head) + before), values.Length);
        }
        public void Assign(ReadOnlySpan<T> values) {
            byte* head = XCtl.Write(c, p, v);
            fixed (T* from = values) Native.xc_assign(c, Made.Type.P, head, from, (uint)values.Length);
            if (XType<T>.Optional) XT.Clean<T>(XHead.Data(head), values.Length);
        }

        // New elements have the values that C++ gives a new T.
        public void Resize(int count) => XList.Resize(c, Made.Type.P, XCtl.Write(c, p, v), count);
        public void Reserve(int count) => XList.Reserve(c, Made.Type.P, XCtl.Write(c, p, v), count);
        public void Clear() => Native.xc_clear_elements(c, Made.Type.P, XCtl.Write(c, p, v));

        public Enumerator GetEnumerator() => new Enumerator(this);

        // Looks at the vector again at each step, so the loop may change it.
        public struct Enumerator {
            readonly XVector<T> vector;
            int next;
            internal Enumerator(XVector<T> vector) { this.vector = vector; next = 0; Current = default; }
            public T Current { [MethodImpl(XT.Inline)] get; private set; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                byte* head = XCtl.Read(vector.c, vector.p, vector.v);
                if ((uint)next >= ((XHead*)head)->size) return false;
                Current = ((T*)XHead.Data(head))[next++];
                return true;
            }
        }
    }

    // XVector<T> of strings, containers, and records that hold them. Elements are views: valid until this list gets or loses
    // elements. Add and Insert return the new element, as C++ starts it.
    public readonly unsafe struct XVectorOf<V> : IXView<XVectorOf<V>> where V : struct, IXView<V> {
        static class Made {
            internal static readonly XTypeRef Element = default(V).Type;
            internal static readonly XTypeRef Type = XT.Vector(Element);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XVectorOf(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XVectorOf<V> IXView<XVectorOf<V>>.At(XCtl* c, byte* place, uint version) => new XVectorOf<V>(c, place, version);
        int IXView<XVectorOf<V>>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XVectorOf<V>>.Align { [MethodImpl(XT.Inline)] get => 4; }
        XTypeRef IXView<XVectorOf<V>>.Type => Made.Type;

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHead*)XCtl.Read(c, p, v))->size; }

        public V this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                byte* head = XCtl.Read(c, p, v);
                if ((uint)index >= ((XHead*)head)->size) XThrow.Index();
                return default(V).At(c, XHead.Data(head) + (long)index * default(V).Stride, c->version);
            }
        }

        public V Add() {
            byte* head = XCtl.Write(c, p, v);
            uint count = ((XHead*)head)->size;
            if (!XHead.HasPlace(head, count)) return New(Native.xc_add(c, Made.Type.P, head));
            byte* place = XHead.Data(head) + (long)count * default(V).Stride;
            var bytes = new Span<byte>(place, default(V).Stride);
            if (Made.Element.Start == null) bytes.Clear();
            else new ReadOnlySpan<byte>(Made.Element.Start, default(V).Stride).CopyTo(bytes);
            ((XHead*)head)->size = count + 1;
            return New(place);
        }
        public V Insert(int index) {
            byte* head = XCtl.Write(c, p, v);
            if ((uint)index > ((XHead*)head)->size) XThrow.Index();
            return New(Native.xc_insert(c, Made.Type.P, head, (uint)index));
        }
        [MethodImpl(XT.Inline)]
        V New(byte* place) => default(V).At(c, place, c->version);

        public void RemoveAt(int index) => RemoveRange(index, 1);
        public void RemoveRange(int index, int count) => XList.RemoveRange(c, Made.Type.P, XCtl.Write(c, p, v), index, count);
        // Removes the elements that `match` is true for, and returns how many. The others keep their order.
        public int RemoveAll(Predicate<V> match) {
            XCtl.Write(c, p, v);
            int count = Count;
            using var gone = new XMarks(count, stackalloc ulong[XMarks.OnStack]);
            for (int i = 0; i < count; ++i) {
                if (match(this[i])) gone.Add(i);
                if (Count != count) XThrow.ChangedByMatch();
            }
            return gone.Remove(c, Made.Type.P, p);
        }

        public void Resize(int count) => XList.Resize(c, Made.Type.P, XCtl.Write(c, p, v), count);
        public void Reserve(int count) => XList.Reserve(c, Made.Type.P, XCtl.Write(c, p, v), count);
        public void Clear() => Native.xc_clear_elements(c, Made.Type.P, XCtl.Write(c, p, v));

        public Enumerator GetEnumerator() => new Enumerator(this);

        // Looks at the vector again at each step: elements that the loop adds behind this one are visited too.
        public struct Enumerator {
            readonly XVectorOf<V> vector;
            int index;
            internal Enumerator(XVectorOf<V> vector) { this.vector = vector; index = -1; }
            public V Current { [MethodImpl(XT.Inline)] get => vector[index]; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => (uint)++index < ((XHead*)XCtl.Read(vector.c, vector.p, vector.v))->size;
        }
    }

    // What both kinds of lists do in the same way.
    internal static unsafe class XList {
        internal static void RemoveRange(XCtl* c, void* type, byte* head, int index, int count) {
            uint size = ((XHead*)head)->size;
            if ((uint)index > size || (uint)count > size - (uint)index) XThrow.Index();
            Native.xc_erase(c, type, head, (uint)index, (uint)count);
        }
        internal static void Resize(XCtl* c, void* type, byte* head, int count) {
            if (count < 0) XThrow.Index();
            Native.xc_resize(c, type, head, (uint)count);
        }
        internal static void Reserve(XCtl* c, void* type, byte* head, int count) {
            if (count < 0) XThrow.Index();
            Native.xc_reserve_elements(c, type, head, (uint)count);
        }
    }

    // One bit for each element that goes.
    internal unsafe ref struct XMarks {
        internal const int OnStack = 16;
        readonly ulong[] rented;
        readonly Span<ulong> marks;
        int count;
        internal XMarks(int elements, Span<ulong> stack) {
            int words = (elements + 63) / 64;
            rented = words > OnStack ? ArrayPool<ulong>.Shared.Rent(words) : null;
            marks = rented ?? stack;
            marks.Clear();
            count = 0;
        }
        internal void Add(int index) {
            marks[index / 64] |= 1ul << (index % 64);
            ++count;
        }
        internal int Remove(XCtl* c, void* type, byte* head) {
            if (count != 0) {
                fixed (ulong* gone = marks) Native.xc_erase_marked(c, type, head, gone);
            }
            return count;
        }
        internal void Dispose() {
            if (rented != null) ArrayPool<ulong>.Shared.Return(rented);
        }
    }

    // A std::array of values without containers that is a field of a record.
    public readonly unsafe struct XArray<T> where T : unmanaged {
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        readonly int length;
        [MethodImpl(XT.Inline)]
        public XArray(XCtl* c, byte* place, uint version, int length) {
            this.c = c;
            p = place;
            v = version;
            this.length = length;
        }
        public int Length => length;
        // As those of XVector.
        public ReadOnlySpan<T> Span { [MethodImpl(XT.Inline)] get => new ReadOnlySpan<T>(XCtl.Read(c, p, v), length); }
        public Span<T> EditSpan {
            get {
                if (XType<T>.Optional) XThrow.NoSpan();
                return new Span<T>(XCtl.Write(c, p, v), length);
            }
        }
        public T this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                if ((uint)index >= (uint)length) XThrow.Index();
                return ((T*)XCtl.Read(c, p, v))[index];
            }
        }
        [MethodImpl(XT.Inline)]
        public void Set(int index, T value) {
            if ((uint)index >= (uint)length) XThrow.Index();
            XT.Put((byte*)((T*)XCtl.Write(c, p, v) + index), value);
        }
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XArray<T> array;
            int index;
            internal Enumerator(XArray<T> array) { this.array = array; index = -1; }
            public T Current { [MethodImpl(XT.Inline)] get => array[index]; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < array.length;
        }
    }

    // A std::array of strings, containers, or records that hold them.
    public readonly unsafe struct XArrayOf<V> where V : struct, IXView<V> {
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        readonly int length;
        [MethodImpl(XT.Inline)]
        public XArrayOf(XCtl* c, byte* place, uint version, int length) {
            this.c = c;
            p = place;
            v = version;
            this.length = length;
        }
        public int Length => length;
        public V this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                if ((uint)index >= (uint)length) XThrow.Index();
                return default(V).At(c, p + (long)index * default(V).Stride, v);
            }
        }
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XArrayOf<V> array;
            int index;
            internal Enumerator(XArrayOf<V> array) { this.array = array; index = -1; }
            public V Current { [MethodImpl(XT.Inline)] get => array[index]; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < array.length;
        }
    }
}
