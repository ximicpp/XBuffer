using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // The head of a string or container. The lowest two bits of `word` are its state; the others are the distance from the head
    // to its first element, or the characters of a short string.
    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    internal unsafe struct XHead {
        public ulong word;
        public uint size;

        internal const uint Short = 2, Roomy = 3;   // states

        [MethodImpl(XT.Inline)]
        internal static byte* Data(byte* head) => head + (long)(((XHead*)head)->word & ~3UL);
        // Of a container that has room to spare: how many elements its block has room for, and what lies in front of it.
        [MethodImpl(XT.Inline)]
        internal static uint Room(byte* data) => *(uint*)(data - 8);
        [MethodImpl(XT.Inline)]
        internal static uint Front(byte* data) => *(uint*)(data - 4);

        // Is there a place behind the last element? Then the core would do nothing but write there.
        [MethodImpl(XT.Inline)]
        internal static bool HasPlace(byte* head, uint size) =>
            ((uint)((XHead*)head)->word & 3) == Roomy && size < Room(Data(head));

        [MethodImpl(XT.Inline)]
        internal static ReadOnlySpan<byte> Text(byte* head) {
            uint start = (uint)((XHead*)head)->word;
            return (start & 3) == Short ? new ReadOnlySpan<byte>(head + 1, (int)(start >> 2 & 63))
                                        : new ReadOnlySpan<byte>(Data(head), (int)((XHead*)head)->size);
        }
    }

    // What C# and the native core share about one buffer: the start of XCtl in xbuffer_core.h. The memory is never given back to the system,
    // so a view that outlives its buffer finds another version here and throws. Used by generated code only.
    [EditorBrowsable(EditorBrowsableState.Never)]
    [StructLayout(LayoutKind.Sequential)]
    public unsafe struct XCtl {
        internal byte* root;
        internal uint version;
        internal uint writing;      // the version while an Edit is open, else 0
        internal uint checks;
        internal uint error;
        internal uint quiet;        // 1: an Edit that only writes values needs no call of the core
        internal uint untold;       // 1: there was one since the last call of the core, or one is open
        internal uint sendable;     // the size of the image if there is nothing to do before it is sent, else 0
        internal uint ask;          // 1: C++ is at work in the buffer, or it is gone: call Ask before anything else
        internal void* core;        // null: disposed

        internal const int Header = 32;     // the bytes in front of the root

        // What xc_begin and xc_end do for such an Edit.
        [MethodImpl(XT.Inline)]
        internal static void Begin(XCtl* c) {
            c->untold = 1;
            c->writing = c->version = After(c->version);
        }
        [MethodImpl(XT.Inline)]
        internal static void End(XCtl* c) {
            c->version = After(c->writing);     // the core has not heard of the Edit, so nobody has changed `version`
            c->writing = 0;
        }
        [MethodImpl(XT.Inline)]
        static uint After(uint version) => version != uint.MaxValue ? version + 1 : 1;    // 0 is no version

        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Ask(XCtl* c) {
            if (c == Nothing) XThrow.Disposed();
            if (c->core == null)
                throw new ObjectDisposedException("XBuffer", "XBuffer: the C++ program has destroyed the buffer");
            Native.xc_look(c);
        }

        // The place of a view that is going to be read, or changed.
        [MethodImpl(XT.Inline)]
        public static byte* Read(XCtl* c, byte* place, uint version) {
            if (c->version != version) Check(c, place, version);
            return place;
        }
        [MethodImpl(XT.Inline)]
        public static byte* Write(XCtl* c, byte* place, uint version) {
            if (c->writing != version) CheckWrite(c, place, version);
            return place;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        static void CheckWrite(XCtl* c, byte* place, uint version) {
            if (c->version == version)
                throw new InvalidOperationException("XBuffer: change a buffer inside buffer.Edit(...), through the root that it passes");
            Check(c, place, version);
        }
        [MethodImpl(MethodImplOptions.NoInlining)]
        static void Check(XCtl* c, byte* place, uint version) {
            bool editing = c->core != null && c->writing != 0;
            uint ended = editing && c->checks != 0 ? Native.xc_ended(c, place, version) : 2;
            if (ended == 0) return;
            throw new InvalidOperationException(
                c == Nothing ? "XBuffer: there is nothing here (TryGetValue returned false)" :
                c->core == null ? "XBuffer: the buffer of this view is disposed, or C++ has destroyed it" :
                ended == 1 ? "XBuffer: this element was removed, or its container has moved it; take it from the container again" :
                editing ? "XBuffer: this view is from before the Edit; take it from the root that Edit passes" :
                "XBuffer: the buffer has changed since this view was taken; take it from Root again");
        }

        // The block of views that name nothing, and of disposed buffers.
        internal static readonly XCtl* Nothing = MakeNothing();
        static XCtl* MakeNothing() {
            var c = (XCtl*)Marshal.AllocHGlobal(sizeof(XCtl));
            *c = default;
            c->version = 1;
            c->ask = 1;
            return c;
        }
    }

#pragma warning disable 0649
    // What every view consists of: CopyFrom looks at one through this.
    internal readonly unsafe struct XView {
        internal readonly XCtl* c;
        internal readonly byte* p;
        internal readonly uint v;
    }
#pragma warning restore 0649

    public static unsafe class XViews {
        // The content of `from` in place of what is here, as `to = from` in C++; it can come from another buffer.
        public static void CopyFrom<V>(this V to, V from) where V : unmanaged, IXView<V> {
            XView t = *(XView*)&to, f = *(XView*)&from;
            XCtl.Write(t.c, t.p, t.v);
            XCtl.Read(f.c, f.p, f.v);
            Native.xc_copy_value(t.c, default(V).Type.P, t.p, f.p);
        }
    }

    internal static class XThrow {
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Index() => throw new ArgumentOutOfRangeException("index");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Key() => throw new KeyNotFoundException("XBuffer: no such key; ask TryGetValue or ContainsKey first");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Disposed() => throw new ObjectDisposedException("XBuffer", "XBuffer: the buffer is disposed");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void NoValue() => throw new InvalidOperationException("XBuffer: no value");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void ChangedByMatch() =>
            throw new InvalidOperationException("XBuffer: the function that RemoveAll asks has changed the list");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void NoSpan() =>
            throw new NotSupportedException("XBuffer: elements with an XOptional are changed one by one, with Set");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void NotAttached(XError error, string type) => throw (
            error == XError.WrongType ? new XBufferException(error, "the C++ buffer does not hold a " + type +
                                                             ", or its C# code is from another version of the C++ type") :
            error == XError.Refused ? new XBufferException(error, "this is not the handle() of an XShared<T>, or the C++ " +
                                                           "program has another version of XBuffer than xbuffer_core, or one " +
                                                           "of them is built with AddressSanitizer") :
            new XBufferException(error));
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Failed(XError error) => throw new XBufferException(error);
    }
}
