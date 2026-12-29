using System;
using System.Buffers;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // XVector<T> of numbers, enums and plain structs: `list[3].hp -= 5` and `foreach (ref T x in list)` change the elements. Such
    // a reference, and the Span, are valid until elements come or go; nothing looks at them afterwards.
    public readonly unsafe struct XVector<T> : IXView<XVector<T>> where T : unmanaged {
        static class Made {
            internal static readonly XTypeRef Type = XT.Vector(XType<T>.Ref);
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XVector(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XVector<T> IXView<XVector<T>>.At(XCtl* c, byte* place, uint number) => new XVector<T>(c, place, number);
        static int IXView<XVector<T>>.Stride => sizeof(XHandle);
        static int IXView<XVector<T>>.Align => 4;
        static XTypeRef IXView<XVector<T>>.Type => Made.Type;

        byte* Handle { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(XHandle)); }

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHandle*)Handle)->size; }

        public Span<T> Span {
            [MethodImpl(XT.Inline)]
            get {
                if (c->stamp != v) return new Span<T>(XList.Seen(c, p, v, sizeof(T), out int count), count);
                var list = (XHandle*)p;
                return new Span<T>(XCtl.Content(c, list->at), (int)list->size);
            }
        }
        public ref T this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                if (c->stamp != v) return ref *(T*)XList.Seen(c, p, v, sizeof(T), index);
                var list = (XHandle*)p;
                if ((uint)index >= list->size) XThrow.Index();
                return ref ((T*)XCtl.Content(c, list->at))[index];
            }
        }

        [MethodImpl(XT.Inline)]
        public void Add(T value) {
            var list = (XHandle*)Handle;
            uint size = list->size;
            byte* content = XCtl.ContentWithRoom(c, list->at);
            if (size < XCtl.Capacity(content)) {
                ((T*)content)[size] = value;
                list->size = size + 1;
            } else {
                AddSlowly(c, p, value);
            }
        }
        // Static: a view whose address is taken stays in memory.
        [MethodImpl(MethodImplOptions.NoInlining)]
        static void AddSlowly(XCtl* c, byte* list, T value) => Native.xc_push(c, Made.Type.P, list, &value);

        public void Insert(int index, T value) => InsertRange(index, new ReadOnlySpan<T>(in value));
        public void RemoveAt(int index) => RemoveRange(index, 1);
        public void RemoveRange(int index, int count) => XList.RemoveRange(c, Made.Type.P, Handle, index, count);
        // Removes the elements that `match` is true for, and returns how many. The others keep their order.
        public int RemoveAll(Predicate<T> match) {
            int count = Count;
            using var gone = new XMarks(count, stackalloc ulong[XMarks.OnStack]);
            for (int i = 0; i < count; ++i) {
                if (match(this[i])) gone.Add(i);
                if (Count != count) XThrow.ChangedByMatch();
            }
            return gone.Remove(c, Made.Type.P, p);
        }

        // Many at once; `values` may lie in this message, also in this list.
        public void AddRange(ReadOnlySpan<T> values) => InsertRange(Count, values);
        public void InsertRange(int index, ReadOnlySpan<T> values) {
            byte* list = Handle;
            if ((uint)index > ((XHandle*)list)->size) XThrow.Index();
            fixed (T* from = values) {
                if (from != null) Native.xc_insert(c, Made.Type.P, list, (uint)index, (uint)values.Length, from);
            }
        }
        public void Assign(ReadOnlySpan<T> values) {
            byte* list = Handle;
            fixed (T* from = values) Native.xc_assign(c, Made.Type.P, list, from, (uint)values.Length);
        }

        // New elements have the values that C++ gives a new T.
        public void Resize(int count) => XList.Resize(c, Made.Type.P, Handle, count);
        public void Reserve(int count) => XList.Reserve(c, Made.Type.P, Handle, count);
        public void Clear() => Native.xc_clear_elements(c, Made.Type.P, Handle);

        // Looks at the list again at each step, so the loop may change it.
        [MethodImpl(XT.Inline)]
        public Enumerator GetEnumerator() => new Enumerator(this);
        public ref struct Enumerator {
            readonly XVector<T> list;
            int next;
            T* current;
            [MethodImpl(XT.Inline)]
            internal Enumerator(XVector<T> list) { this.list = list; next = 0; current = null; }
            public readonly ref T Current { [MethodImpl(XT.Inline)] get => ref *current; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                if (next >= list.Count) return false;
                current = (T*)Unsafe.AsPointer(ref list[next++]);
                return true;
            }
        }
    }

    // XVector<T> of strings, containers, XOptional, and records that hold them. Elements are views: valid until elements come or
    // go in front of them, or the list has to grow. Add and Insert return the new element, as C++ starts it.
    public readonly unsafe struct XVectorOf<V> : IXView<XVectorOf<V>> where V : struct, IXView<V> {
        static class Made {
            internal static readonly XTypeRef Type = XT.Vector(V.Type);
            internal static readonly byte* Start = V.Type.Start;
        }

        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XVectorOf(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XVectorOf<V> IXView<XVectorOf<V>>.At(XCtl* c, byte* place, uint number) => new XVectorOf<V>(c, place, number);
        static int IXView<XVectorOf<V>>.Stride => sizeof(XHandle);
        static int IXView<XVectorOf<V>>.Align => 4;
        static XTypeRef IXView<XVectorOf<V>>.Type => Made.Type;

        internal byte* Handle { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(XHandle)); }
        internal XCtl* Control => c;

        public int Count { [MethodImpl(XT.Inline)] get => (int)((XHandle*)Handle)->size; }

        public V this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                uint now = XCtl.See(c, p, v, sizeof(XHandle));
                var list = (XHandle*)p;
                if ((uint)index >= list->size) XThrow.Index();
                return V.At(c, XCtl.Content(c, list->at) + (nint)index * V.Stride, now);
            }
        }

        [MethodImpl(XT.Inline)]
        public V Add() {
            var list = (XHandle*)Handle;
            uint size = list->size;
            byte* place = XCtl.ContentWithRoom(c, list->at);
            if (size >= XCtl.Capacity(place)) return New(c, AddSlowly(c, p));
            place += (nint)size * V.Stride;
            list->size = size + 1;
            if (Made.Start == null) Unsafe.InitBlockUnaligned(place, 0, (uint)V.Stride);
            else Unsafe.CopyBlockUnaligned(place, Made.Start, (uint)V.Stride);
            return V.At(c, place, v);
        }
        [MethodImpl(MethodImplOptions.NoInlining)]
        static byte* AddSlowly(XCtl* c, byte* list) => (byte*)Native.xc_push(c, Made.Type.P, list, null);
        public V Insert(int index) {
            byte* list = Handle;
            if ((uint)index > ((XHandle*)list)->size) XThrow.Index();
            return New(c, Native.xc_insert(c, Made.Type.P, list, (uint)index, 1, null));
        }
        static V New(XCtl* c, byte* place) => V.At(c, place, XCtl.Now(c, place, V.Stride));

        public void RemoveAt(int index) => RemoveRange(index, 1);
        public void RemoveRange(int index, int count) => XList.RemoveRange(c, Made.Type.P, Handle, index, count);
        // Removes the elements that `match` is true for, and returns how many. The others keep their order.
        public int RemoveAll(Predicate<V> match) {
            int count = Count;
            using var gone = new XMarks(count, stackalloc ulong[XMarks.OnStack]);
            for (int i = 0; i < count; ++i) {
                if (match(this[i])) gone.Add(i);
                if (Count != count) XThrow.ChangedByMatch();
            }
            return gone.Remove(c, Made.Type.P, p);
        }

        public void Resize(int count) => XList.Resize(c, Made.Type.P, Handle, count);
        public void Reserve(int count) => XList.Reserve(c, Made.Type.P, Handle, count);
        public void Clear() => Native.xc_clear_elements(c, Made.Type.P, Handle);

        // Looks at the list again at each step: elements that the loop adds behind this one are visited too.
        [MethodImpl(XT.Inline)]
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XCtl* c;
            readonly byte* p;
            ulong state;                    // XCtl.State() when the list was looked at. The upper half is the number of this view
            ulong seen;                     // the handle of the list
            byte* place, end;
            [MethodImpl(XT.Inline)]
            internal Enumerator(XVectorOf<V> list) {
                c = list.c;
                p = list.p;
                state = (ulong)list.v << 32;
                seen = 0;
                end = null;
                place = end - V.Stride;
            }
            public readonly V Current { [MethodImpl(XT.Inline)] get => V.At(c, place, (uint)(state >> 32)); }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() {
                place += V.Stride;
                // The first element, or something has changed. A large list can get other memory and keep its handle: then `state`
                // is another one.
                if (XCtl.State(c) != state || Unsafe.ReadUnaligned<ulong>(p) != seen) {
                    state = (ulong)XCtl.See(c, p, (uint)(state >> 32), sizeof(XHandle)) << 32 | c->roomLast;
                    nint before = (nint)(place - end) + (nint)(seen >> 32) * V.Stride;
                    seen = Unsafe.ReadUnaligned<ulong>(p);
                    byte* content = XCtl.Content(c, ((XHandle*)p)->at);
                    place = content + before;
                    end = content + (nint)(seen >> 32) * V.Stride;
                }
                return place < end;
            }
        }
    }

    // What both kinds of lists do in the same way.
    internal static unsafe class XList {
        // While each access has to be seen: the place of one element, or of all.
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static byte* Seen(XCtl* c, byte* p, uint v, int stride, int index) {
            uint now = XCtl.Look(c, p, v, sizeof(XHandle));
            var list = (XHandle*)p;
            if ((uint)index >= list->size) XThrow.Index();
            return XCtl.At(c, XCtl.Content(c, list->at) + (nint)index * stride, now, stride);
        }
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static byte* Seen(XCtl* c, byte* p, uint v, int stride, out int count) {
            uint now = XCtl.Look(c, p, v, sizeof(XHandle));
            count = (int)((XHandle*)p)->size;
            return count == 0 ? null : XCtl.At(c, XCtl.Content(c, ((XHandle*)p)->at), now, count * stride);
        }

        internal static void RemoveRange(XCtl* c, void* type, byte* list, int index, int count) {
            uint size = ((XHandle*)list)->size;
            if ((uint)index > size || (uint)count > size - (uint)index) XThrow.Index();
            Native.xc_erase(c, type, list, (uint)index, (uint)count);
        }
        internal static void Resize(XCtl* c, void* type, byte* list, int count) {
            if (count < 0) XThrow.Index();
            Native.xc_resize(c, type, list, (uint)count);
        }
        internal static void Reserve(XCtl* c, void* type, byte* container, int count) {
            if (count < 0) XThrow.Index();
            Native.xc_reserve_elements(c, type, container, (uint)count);
        }
    }

    public static unsafe class XTexts {
        // The text can be one of this list.
        public static void Add(this XVectorOf<XString> list, ReadOnlySpan<byte> utf8) => list.Insert(list.Count, utf8);
        public static void Add(this XVectorOf<XString> list, string text) => list.Insert(list.Count, text);
        public static void Insert(this XVectorOf<XString> list, int index, ReadOnlySpan<byte> utf8) {
            byte* handle = list.Handle;
            if ((uint)index > ((XHandle*)handle)->size) XThrow.Index();
            fixed (byte* t = utf8) Native.xc_insert_text(list.Control, handle, (uint)index, t, (uint)utf8.Length);
        }
        public static void Insert(this XVectorOf<XString> list, int index, string text) {
            using var utf8 = new XUtf8(text, stackalloc byte[XUtf8.OnStack]);
            list.Insert(index, utf8.Bytes);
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
        internal readonly int Remove(XCtl* c, void* type, byte* list) {
            if (count != 0) {
                fixed (ulong* gone = marks) Native.xc_erase_marked(c, type, list, gone);
            }
            return count;
        }
        internal readonly void Dispose() {
            if (rented != null) ArrayPool<ulong>.Shared.Return(rented);
        }
    }

    // A std::array of strings, containers, XOptional, or records that hold them. One of plain values is a struct.
    public readonly unsafe struct XArrayOf<V> where V : struct, IXView<V> {
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        readonly int length;
        [MethodImpl(XT.Inline)]
        public XArrayOf(XCtl* c, byte* place, uint number, int length) {
            this.c = c;
            p = place;
            v = number;
            this.length = length;
        }
        public int Length => length;
        public V this[int index] {
            [MethodImpl(XT.Inline)]
            get {
                if ((uint)index >= (uint)length) XThrow.Index();
                return V.At(c, p + (nint)index * V.Stride, v);
            }
        }
        public Enumerator GetEnumerator() => new Enumerator(this);
        public struct Enumerator {
            readonly XArrayOf<V> array;
            int index;
            internal Enumerator(XArrayOf<V> array) { this.array = array; index = -1; }
            public readonly V Current { [MethodImpl(XT.Inline)] get => array[index]; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++index < array.length;
        }
    }
}
