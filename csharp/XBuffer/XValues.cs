using System;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // C++ bool as an element or a field of a struct: one byte. A byte other
    // than 0 and 1 would be an undefined C# bool, so the byte has its own type;
    // it converts to and from bool.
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

    // XOptional<T> of a value without containers. It is a value itself: read
    // it, change the copy, assign it back; a T converts to it, and
    // default(XOptional<T>) is the absent one.
    [StructLayout(LayoutKind.Sequential)]
    public readonly struct XOptional<T> where T : unmanaged {
        readonly byte state;    // any value but 1 reads as absent
        readonly T value;
        public XOptional(T value) {
            this = default;
            state = 1;
            this.value = value;
        }
        public bool HasValue => state == 1;
        public T Value => state == 1 ? value : throw new InvalidOperationException("XBuffer: no value");
        public T GetValueOrDefault(T fallback = default) => state == 1 ? value : fallback;
        public bool TryGetValue(out T value) {
            value = GetValueOrDefault();
            return state == 1;
        }
        public static implicit operator XOptional<T>(T value) => new XOptional<T>(value);
        public override string ToString() => state == 1 ? value.ToString() : "";
    }

    // XOptional<T> of a value that holds strings or containers.
    public readonly unsafe struct XOptionalOf<V> : IXView<XOptionalOf<V>> where V : struct, IXView<V> {
        static class Table {
            internal static readonly XTypeRef Type =
                XT.Record(default(V).Align + default(V).Stride, default(V).Align, (default(V).Align, default(V).Type));
        }
        readonly XCtl* c;
        readonly uint o, v;
        public XOptionalOf(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XOptionalOf<V> IXView<XOptionalOf<V>>.At(XCtl* c, uint offset, uint version) => new XOptionalOf<V>(c, offset, version);
        int IXView<XOptionalOf<V>>.Stride => default(V).Align + default(V).Stride;
        int IXView<XOptionalOf<V>>.Align => default(V).Align;
        XTypeRef IXView<XOptionalOf<V>>.Type => Table.Type;

        public bool HasValue => *XCtl.At(c, o, v) == 1;
        public V Value => HasValue ? Held : throw new InvalidOperationException("XBuffer: no value");
        public bool TryGetValue(out V value) {
            bool has = HasValue;
            value = has ? Held : default(V).At(XCtl.Nothing, 0, 0);
            return has;
        }
        V Held => default(V).At(c, o + (uint)default(V).Align, v);

        // A new empty value in place of the old one.
        public V Emplace() {
            Reset();
            *XCtl.At(c, o, v) = 1;
            return default(V).At(c, XCtl.Offset(c, o, v) + (uint)default(V).Align, c->version);
        }
        // No value; what it held is freed.
        public void Reset() {
            uint at = XCtl.Offset(c, o, v);
            XCtl.Reset(c, default(V).Type.P, at + (uint)default(V).Align);
            c->image[at] = 0;
        }
    }
}
