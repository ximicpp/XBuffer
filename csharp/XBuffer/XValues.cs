using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // C++ bool as an element or a field of a struct. A byte other than 0 and 1 would be an undefined C# bool, so the byte has
    // its own type; it converts to and from bool.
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

    // XOptional<T> of a value without containers. It is a value itself: read it, change the copy, assign it back; a T converts
    // to it, and default(XOptional<T>) is the absent one.
    [StructLayout(LayoutKind.Sequential)]
    public readonly struct XOptional<T> : IXValue where T : unmanaged {
        static class Made {
            internal static readonly XTypeRef Type = XT.Value<XOptional<T>>(XT.Optional(XType<T>.Ref));
        }
        XTypeRef IXValue.Type => Made.Type;

        readonly T value;
        readonly XBool has;
        public XOptional(T value) {
            this = default;
            this.value = value;
            has = true;
        }
        public bool HasValue => has;
        public T Value {
            get {
                if (!has) XThrow.NoValue();
                return value;
            }
        }
        public T GetValueOrDefault(T fallback = default) => has ? value : fallback;
        public bool TryGetValue(out T value) {
            value = GetValueOrDefault();
            return has;
        }
        public static implicit operator XOptional<T>(T value) => new XOptional<T>(value);
        public override string ToString() => has ? value.ToString() : "";
    }

    // XOptional<T> of a value that holds strings or containers.
    public readonly unsafe struct XOptionalOf<V> : IXView<XOptionalOf<V>> where V : struct, IXView<V> {
        static class Made {
            internal static readonly XTypeRef Type = XT.Optional(default(V).Type);
        }
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XOptionalOf(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XOptionalOf<V> IXView<XOptionalOf<V>>.At(XCtl* c, byte* place, uint version) => new XOptionalOf<V>(c, place, version);
        int IXView<XOptionalOf<V>>.Stride { [MethodImpl(XT.Inline)] get => XT.Up(default(V).Stride + 1, default(V).Align); }
        int IXView<XOptionalOf<V>>.Align { [MethodImpl(XT.Inline)] get => default(V).Align; }
        XTypeRef IXView<XOptionalOf<V>>.Type => Made.Type;

        public bool HasValue => XCtl.Read(c, p, v)[default(V).Stride] != 0;
        public V Value {
            get {
                if (!HasValue) XThrow.NoValue();
                return default(V).At(c, p, c->version);
            }
        }
        public bool TryGetValue(out V value) {
            bool has = HasValue;
            value = has ? default(V).At(c, p, c->version) : default(V).At(XCtl.Nothing, null, 0);
            return has;
        }

        // A new value, as C++ starts it, in place of the old one.
        public V Emplace() {
            byte* place = Native.xc_emplace(c, Made.Type.P, XCtl.Write(c, p, v));
            return default(V).At(c, place, c->version);
        }
        // No value.
        public void Reset() => Native.xc_reset(c, Made.Type.P, XCtl.Write(c, p, v));
    }
}
