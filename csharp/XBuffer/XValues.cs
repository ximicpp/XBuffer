using System;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // C++ bool. A byte other than 0 and 1 would be an undefined C# bool, so the byte has its own type; it converts to and from bool.
    public readonly struct XBool : IEquatable<XBool>, IComparable<XBool> {
        readonly byte value;
        XBool(bool b) { value = b ? (byte)1 : (byte)0; }
        public static implicit operator bool(XBool b) => b.value != 0;
        public static implicit operator XBool(bool b) => new XBool(b);
        public bool Equals(XBool other) => (bool)this == (bool)other;
        public override bool Equals(object other) => other is XBool b && Equals(b);
        public override int GetHashCode() => value != 0 ? 1 : 0;
        public int CompareTo(XBool other) => ((bool)this).CompareTo((bool)other);
        public override string ToString() => value != 0 ? "True" : "False";
    }

    // XOptional<T> of a plain value: the value, a byte that says whether there is one, and zeros up to a multiple of its alignment.
    // Without a value its bytes are zeros too.
    public readonly unsafe struct XOptional<T> : IXView<XOptional<T>> where T : unmanaged {
        static class Made {
            internal static readonly XTypeRef Type = XT.Optional(XType<T>.Ref);
        }
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XOptional(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XOptional<T> IXView<XOptional<T>>.At(XCtl* c, byte* place, uint number) => new XOptional<T>(c, place, number);
        static int IXView<XOptional<T>>.Stride { [MethodImpl(XT.Inline)] get => XT.Up(sizeof(T) + 1, XT.AlignOf<T>()); }
        static int IXView<XOptional<T>>.Align { [MethodImpl(XT.Inline)] get => XT.AlignOf<T>(); }
        static XTypeRef IXView<XOptional<T>>.Type => Made.Type;

        byte* Place { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(T) + 1); }

        public bool HasValue { [MethodImpl(XT.Inline)] get => Place[sizeof(T)] != 0; }
        public ref T Value {
            [MethodImpl(XT.Inline)]
            get {
                byte* place = Place;
                if (place[sizeof(T)] == 0) XThrow.NoValue();
                return ref *(T*)place;
            }
        }
        public bool TryGetValue(out T value) {
            byte* place = Place;
            value = *(T*)place;
            return place[sizeof(T)] != 0;
        }
        public T GetValueOrDefault(T fallback = default) => TryGetValue(out T value) ? value : fallback;

        public void Set(T value) {
            byte* place = Place;
            *(T*)place = value;
            place[sizeof(T)] = 1;
        }
        // No value.
        public void Reset() => new Span<byte>(Place, sizeof(T) + 1).Clear();
        public override string ToString() => TryGetValue(out T value) ? value.ToString() : "";
    }

    // XOptional<T> of anything else.
    public readonly unsafe struct XOptionalOf<V> : IXView<XOptionalOf<V>> where V : struct, IXView<V> {
        static class Made {
            internal static readonly XTypeRef Type = XT.Optional(V.Type);
        }
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XOptionalOf(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XOptionalOf<V> IXView<XOptionalOf<V>>.At(XCtl* c, byte* place, uint number) => new XOptionalOf<V>(c, place, number);
        static int IXView<XOptionalOf<V>>.Stride { [MethodImpl(XT.Inline)] get => XT.Up(V.Stride + 1, V.Align); }
        static int IXView<XOptionalOf<V>>.Align { [MethodImpl(XT.Inline)] get => V.Align; }
        static XTypeRef IXView<XOptionalOf<V>>.Type => Made.Type;

        public bool HasValue { [MethodImpl(XT.Inline)] get => *XCtl.At(c, p + V.Stride, v, 1) != 0; }
        public V Value {
            get {
                if (!TryGetValue(out V value)) XThrow.NoValue();
                return value;
            }
        }
        public bool TryGetValue(out V value) {
            uint now = XCtl.See(c, p + V.Stride, v, 1);
            bool has = p[V.Stride] != 0;
            value = has ? V.At(c, p, now) : V.At(XCtl.Nothing, null, 0);
            return has;
        }

        // A new value, as C++ starts it, in place of the old one.
        public V Emplace() {
            byte* place = Native.xc_emplace(c, Made.Type.P, XCtl.At(c, p, v, V.Stride + 1));
            return V.At(c, place, XCtl.Now(c, place, 1));
        }
        // No value.
        public void Reset() => Native.xc_reset(c, Made.Type.P, XCtl.At(c, p, v, V.Stride + 1));
    }
}
