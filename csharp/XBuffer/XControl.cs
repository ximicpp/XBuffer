using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // Every string, list and map in a message. The lowest bits of `at` say what it is: 00 a block with a Room in front of it, 01 an
    // exact block, 10 a text of up to 7 bytes that lies here. The rest is the offset of the block. docs/FORMAT.md
    [StructLayout(LayoutKind.Sequential)]
    internal struct XHandle {
        internal uint at, size;
    }

    // The control block of a buffer: XCtl in xbuffer_core.h, which is the beginning of XBuffer<T> in C++. Its memory is never given
    // back to the system, so a view that outlives its buffer finds another stamp here and throws. For generated code only.
    //
    // A view is this address, that of a place in the message, and a number, which has to be `stamp` at each access. While a
    // transaction or XChecks have to see each access, `stamp` is 0 and every access goes through Look().
    [EditorBrowsable(EditorBrowsableState.Never)]
    [StructLayout(LayoutKind.Sequential)]
    public unsafe struct XCtl {
        internal byte* first, last;
        internal uint firstBytes, lastFrom, lastBytes, roomFirst, roomLast;     // the last two are bytes / 8
        internal uint stamp, current;
        internal uint enter;
        internal ulong version;

        internal const uint Empty = 1, Untouched = 2, Held = 3, Gone = 4;       // `enter`
        internal const int Header = 32;     // the bytes in front of the root

        // The place of a field, which the program is going to read or change. The offset comes on its own, so that the address is
        // made by the load itself.
        [MethodImpl(XT.Inline)]
        public static byte* At(XCtl* c, byte* record, int offset, uint number, int bytes) {
            if (c->stamp != number) Look(c, record + offset, number, bytes);
            return record + offset;
        }
        [MethodImpl(XT.Inline)]
        internal static byte* At(XCtl* c, byte* place, uint number, int bytes) {
            if (c->stamp != number) Look(c, place, number, bytes);
            return place;
        }
        // The same, and the number for views that are taken from this one.
        [MethodImpl(XT.Inline)]
        internal static uint See(XCtl* c, byte* place, uint number, int bytes) =>
            c->stamp == number ? number : Look(c, place, number, bytes);
        // `roomLast` and, above it, `stamp`, in one load. A piece of memory only moves when it is the last one and gets larger, and the
        // next one is larger still. So as long as this is the same, the views are valid and a handle leads to where it led before.
        [MethodImpl(XT.Inline)]
        internal static ulong State(XCtl* c) => *(ulong*)&c->roomLast;
        // The number for a view of a new element.
        [MethodImpl(XT.Inline)]
        internal static uint Now(XCtl* c, byte* place, int bytes) => c->stamp != 0 ? c->stamp : Look(c, place, c->current, bytes);

        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static uint Look(XCtl* c, byte* place, uint number, int bytes) =>
            XSaved.Has(c, place, number, bytes) ? number : LookThere(c, place, number, bytes);
        [MethodImpl(MethodImplOptions.NoInlining)]
        static uint LookThere(XCtl* c, byte* place, uint number, int bytes) {
            uint why = 0;
            uint now = c->enter != Gone ? Native.xc_look(c, place, (uint)bytes, number, &why) : 0;
            if (now != 0) return now;
            throw new InvalidOperationException(
                c == Nothing ? "XBuffer: there is nothing here (TryGetValue returned false)" :
                c->enter == Gone ? "XBuffer: the buffer of this view is disposed" :
                why == 2 ? "XBuffer: this element was removed, or its container has moved it; take it from the container again" :
                "XBuffer: the buffer was sent, received into or laid out anew since this view was taken; take it from Root again");
        }

        // Where a handle leads to. The message is in one piece, or in several while it grows.
        [MethodImpl(XT.Inline)]
        internal static byte* Content(XCtl* c, uint at) {
            if (at < c->firstBytes) return c->first + (at & ~7u);   // the comparison is right with the lowest bits, too
            uint there = at - c->lastFrom;
            return there < c->lastBytes ? c->last + (there & ~7u) : Far(c, at);
        }
        // On its own: a method with a native call in it is slower everywhere.
        [MethodImpl(MethodImplOptions.NoInlining)]
        static byte* Far(XCtl* c, uint at) => Native.xc_at(c, at & ~7u);
        // The content of a list whose block has a Room, in the first or the last piece. For all others one whose Room says 0, so
        // that `size < Capacity(content)` is the only question. An exact block becomes a very large number here.
        [MethodImpl(XT.Inline)]
        internal static byte* ContentWithRoom(XCtl* c, uint at) {
            if (BitOperations.RotateRight(at, 3) < c->roomFirst) return c->first + at;
            uint there = at - c->lastFrom;
            return BitOperations.RotateRight(there, 3) < c->roomLast ? c->last + there : NoRoom;
        }
        [MethodImpl(XT.Inline)]
        internal static uint Capacity(byte* content) => *(uint*)(content - 8);
        static readonly byte* NoRoom = (byte*)NativeMemory.AllocZeroed(8) + 8;
        [MethodImpl(XT.Inline)]
        internal static ReadOnlySpan<byte> Text(XCtl* c, byte* handle) {
            uint at = ((XHandle*)handle)->at;
            return (at & 2) != 0 ? MemoryMarshal.CreateReadOnlySpan(ref handle[1], (int)(at >> 2 & 63))
                                 : MemoryMarshal.CreateReadOnlySpan(ref *Content(c, at), (int)((XHandle*)handle)->size);
        }

        // The control block of a disposed buffer, and that of views that name nothing. Neither is known to the library.
        internal static readonly XCtl* Disposed = MakeGone(), Nothing = MakeGone();
        static XCtl* MakeGone() {
            var c = (XCtl*)NativeMemory.AllocZeroed((nuint)sizeof(XCtl));
            c->stamp = c->current = 1;
            c->enter = Gone;
            return c;
        }
    }

    // What xc_look() has saved in the transactions that this thread has open.
    [StructLayout(LayoutKind.Sequential)]
    internal unsafe struct XSaved {
        ulong* lines;       // a bit for each 64 bytes, or null
        uint bytes;         // of the message before the transaction
        // The fields from here on are not in xbuffer_core.h.
        internal XCtl* c;
        internal XSaved* before;

        [ThreadStatic] internal static XSaved* last;

        [MethodImpl(XT.Inline)]
        internal static bool Has(XCtl* c, byte* place, uint number, int bytes) {
            XSaved* saved = last;
            if (saved == null || saved->c != c || number != c->current || saved->lines == null) return false;
            nuint offset = (nuint)(place - c->first);
            return offset >= saved->bytes ||        // new
                   (offset & 63) + (uint)bytes <= 64 && (saved->lines[offset >> 12] >> (int)(offset >> 6) & 1) != 0;
        }
    }

    // What every view consists of: CopyFrom looks at one through this.
#pragma warning disable CS0649  // nothing writes the fields
    internal readonly unsafe struct XPlace {
        internal readonly XCtl* c;
        internal readonly byte* p;
        internal readonly uint v;
    }
#pragma warning restore CS0649

    public static unsafe class XViews {
        // The content of `from` in place of what is here, as `to = from` in C++; it can come from another buffer.
        public static void CopyFrom<V>(this V to, V from) where V : unmanaged, IXView<V> {
            XPlace t = *(XPlace*)&to, f = *(XPlace*)&from;
            XCtl.At(f.c, f.p, f.v, V.Stride);
            XCtl.At(t.c, t.p, t.v, V.Stride);
            Native.xc_copy_value(t.c, V.Type.P, t.p, f.c, f.p);
        }
    }

    internal static class XThrow {
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Index() => throw new ArgumentOutOfRangeException("index");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Key() => throw new KeyNotFoundException("XBuffer: no such key; ask TryGetValue or ContainsKey first");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Disposed() =>
            throw new ObjectDisposedException("XBuffer", "XBuffer: the buffer is disposed, or its owner in C++ has given it back");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void NoValue() => throw new InvalidOperationException("XBuffer: no value");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void ChangedByMatch() =>
            throw new InvalidOperationException("XBuffer: the function that RemoveAll asks has changed the list");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Failed(XError error) => throw new XBufferException(error);
    }
}
