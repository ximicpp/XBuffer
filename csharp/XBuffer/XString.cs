using System;
using System.Buffers;
using System.Runtime.CompilerServices;
using System.Text;

namespace XBufferNet {
    // XString: UTF-8 text in the buffer.
    public readonly unsafe struct XString : IXView<XString> {
        readonly XCtl* c;
        readonly uint o, v;
        [MethodImpl(XT.Inline)]
        public XString(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        XString IXView<XString>.At(XCtl* c, uint offset, uint version) => new XString(c, offset, version);
        int IXView<XString>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XString>.Align => 4;
        XTypeRef IXView<XString>.Type => XT.String;

        // The bytes in the buffer: valid until the buffer changes. No allocation.
        public ReadOnlySpan<byte> Utf8 { [MethodImpl(XT.Inline)] get => XCtl.Text(XCtl.At(c, o, v)); }
        public int Length => Utf8.Length;   // in bytes
        // Allocates the string.
        public override string ToString() => Encoding.UTF8.GetString(Utf8);

        public void Set(ReadOnlySpan<byte> utf8) => XCtl.SetText(c, XCtl.Offset(c, o, v), utf8);
        public void Set(string text) {
            var utf8 = new XUtf8(text, stackalloc byte[XUtf8.OnStack]);
            Set(utf8.Bytes);
            utf8.Dispose();
        }
    }

    // A string that orders a set or a map: it can be read, not changed.
    public readonly unsafe struct XKeyString {
        readonly XCtl* c;
        readonly uint o, v;
        internal XKeyString(XCtl* c, uint offset, uint version) { this.c = c; o = offset; v = version; }
        public ReadOnlySpan<byte> Utf8 { [MethodImpl(XT.Inline)] get => XCtl.Text(XCtl.At(c, o, v)); }
        public int Length => Utf8.Length;
        public override string ToString() => Encoding.UTF8.GetString(Utf8);
    }

    // A C# string as UTF-8, on the caller's stack when it is short, else in
    // a pooled array.
    internal ref struct XUtf8 {
        internal const int OnStack = 384;
        byte[] rented;
        internal ReadOnlySpan<byte> Bytes;
        internal XUtf8(string text, Span<byte> stack) {
            if (text == null) throw new ArgumentNullException(nameof(text));
            rented = null;
            if (text.Length > OnStack / 3) stack = rented = ArrayPool<byte>.Shared.Rent(Encoding.UTF8.GetMaxByteCount(text.Length));
            Bytes = stack.Slice(0, Encoding.UTF8.GetBytes(text.AsSpan(), stack));
        }
        internal void Dispose() {
            if (rented != null) ArrayPool<byte>.Shared.Return(rented);
            rented = null;
        }
    }
}
