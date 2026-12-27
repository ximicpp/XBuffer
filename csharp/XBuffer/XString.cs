using System;
using System.Buffers;
using System.Runtime.CompilerServices;
using System.Text;

namespace XBufferNet {
    // XString: UTF-8 text in the buffer.
    public readonly unsafe struct XString : IXView<XString> {
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XString(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        [MethodImpl(XT.Inline)]
        XString IXView<XString>.At(XCtl* c, byte* place, uint version) => new XString(c, place, version);
        int IXView<XString>.Stride { [MethodImpl(XT.Inline)] get => sizeof(XHead); }
        int IXView<XString>.Align { [MethodImpl(XT.Inline)] get => 4; }
        XTypeRef IXView<XString>.Type => XT.String;

        // The bytes in the buffer: valid until the buffer changes. No allocation.
        public ReadOnlySpan<byte> Utf8 { [MethodImpl(XT.Inline)] get => XHead.Text(XCtl.Read(c, p, v)); }
        public int Length => Utf8.Length;   // in bytes
        // Allocates the string.
        public override string ToString() => Encoding.UTF8.GetString(Utf8);

        // The text can be a part of this buffer, also of this string.
        public void Set(ReadOnlySpan<byte> utf8) {
            byte* head = XCtl.Write(c, p, v);
            fixed (byte* t = utf8) Native.xc_set_text(c, head, t, (uint)utf8.Length);
        }
        public void Append(ReadOnlySpan<byte> utf8) {
            byte* head = XCtl.Write(c, p, v);
            fixed (byte* t = utf8) Native.xc_append_text(c, head, t, (uint)utf8.Length);
        }
        public void Set(string text) {
            using var utf8 = new XUtf8(text, stackalloc byte[XUtf8.OnStack]);
            Set(utf8.Bytes);
        }
        public void Append(string text) {
            using var utf8 = new XUtf8(text, stackalloc byte[XUtf8.OnStack]);
            Append(utf8.Bytes);
        }
        public void Clear() => Native.xc_clear_text(c, XCtl.Write(c, p, v));
    }

    // The key of a map: it can be read, not changed.
    public readonly unsafe struct XKeyString {
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        internal XKeyString(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }
        public ReadOnlySpan<byte> Utf8 { [MethodImpl(XT.Inline)] get => XHead.Text(XCtl.Read(c, p, v)); }
        public int Length => Utf8.Length;
        public override string ToString() => Encoding.UTF8.GetString(Utf8);
    }

    // A C# string as UTF-8, on the caller's stack when it is short, else in a pooled array.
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
