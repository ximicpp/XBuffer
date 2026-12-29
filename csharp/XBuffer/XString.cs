using System;
using System.Buffers;
using System.Runtime.CompilerServices;
using System.Text;

namespace XBufferNet {
    // XString: UTF-8 text in the message.
    public readonly unsafe struct XString : IXView<XString> {
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        public XString(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        [MethodImpl(XT.Inline)]
        static XString IXView<XString>.At(XCtl* c, byte* place, uint number) => new XString(c, place, number);
        static int IXView<XString>.Stride => sizeof(XHandle);
        static int IXView<XString>.Align => 4;
        static XTypeRef IXView<XString>.Type => XT.String;

        byte* Handle { [MethodImpl(XT.Inline)] get => XCtl.At(c, p, v, sizeof(XHandle)); }

        // The bytes in the message: valid until the text changes, or the view ends. No allocation.
        public ReadOnlySpan<byte> Utf8 { [MethodImpl(XT.Inline)] get => XCtl.Text(c, Handle); }
        public int Length => Utf8.Length;   // in bytes
        // Allocates the string.
        public override string ToString() => Encoding.UTF8.GetString(Utf8);

        // The text can be a part of this message, also of this string.
        public void Set(ReadOnlySpan<byte> utf8) {
            fixed (byte* t = utf8) Native.xc_set_text(c, Handle, t, (uint)utf8.Length);
        }
        public void Append(ReadOnlySpan<byte> utf8) {
            fixed (byte* t = utf8) Native.xc_append_text(c, Handle, t, (uint)utf8.Length);
        }
        public void Set(string text) {
            using var utf8 = new XUtf8(text, stackalloc byte[XUtf8.OnStack]);
            Set(utf8.Bytes);
        }
        public void Append(string text) {
            using var utf8 = new XUtf8(text, stackalloc byte[XUtf8.OnStack]);
            Append(utf8.Bytes);
        }
        public void Clear() => Native.xc_clear_elements(c, XT.String.P, Handle);
    }

    // The key of a map: it can be read, not changed.
    public readonly unsafe struct XKeyString {
        readonly XCtl* c;
        readonly byte* p;
        readonly uint v;
        [MethodImpl(XT.Inline)]
        internal XKeyString(XCtl* c, byte* place, uint number) { this.c = c; p = place; v = number; }
        public ReadOnlySpan<byte> Utf8 { [MethodImpl(XT.Inline)] get => XCtl.Text(c, XCtl.At(c, p, v, sizeof(XHandle))); }
        public int Length => Utf8.Length;
        public override string ToString() => Encoding.UTF8.GetString(Utf8);
    }

    // A C# string as UTF-8, on the caller's stack when it is short, else in a pooled array.
    internal ref struct XUtf8 {
        internal const int OnStack = 384;
        byte[] rented;
        internal ReadOnlySpan<byte> Bytes;
        internal XUtf8(string text, Span<byte> stack) {
            ArgumentNullException.ThrowIfNull(text);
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
