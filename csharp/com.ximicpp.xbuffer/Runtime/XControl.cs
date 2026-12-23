using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // A container head in the image (docs/WIRE_FORMAT.md): the data lies
    // `delta` bytes from the head.
    [StructLayout(LayoutKind.Sequential)]
    internal struct XHead {
        public int delta;
        public uint size, capacity;
    }

    // What C# and the native core share about one buffer. Offsets count from
    // the image's first byte. The memory is never given back to the system: a
    // view that outlives its buffer finds a newer version here and throws.
    // Used by generated code only.
    [EditorBrowsable(EditorBrowsableState.Never)]
    [StructLayout(LayoutKind.Sequential)]
    public unsafe struct XCtl {
        internal byte* image;       // may move at every call into the core
        internal uint version;      // one more for each move of elements a view may name
        internal uint rootEnd;      // offsets below lie in the root object and never move
        internal uint logBase;      // the version before log[0]
        internal int logCount, logCapacity;
        internal uint capacity;     // of the storage at `image`
        internal uint error;        // the XErrc of the last failed call
        internal void* log;
        internal void* core;        // null: disposed
        internal void* next;

        // The address, or the offset, of what a view named at `version`.
        [MethodImpl(XT.Inline)]
        public static byte* At(XCtl* c, uint offset, uint version) =>
            c->image + (c->version == version ? offset : Follow(c, offset, version));

        [MethodImpl(XT.Inline)]
        internal static uint Offset(XCtl* c, uint offset, uint version) =>
            c->version == version ? offset : Follow(c, offset, version);

        [MethodImpl(XT.Inline)]
        internal static XHead* Head(XCtl* c, uint offset, uint version) => (XHead*)At(c, offset, version);

        internal const uint Failed = uint.MaxValue, Removed = uint.MaxValue - 1;

        [MethodImpl(MethodImplOptions.NoInlining)]
        static uint Follow(XCtl* c, uint offset, uint version) {
            uint at = c->core == null ? Failed : Native.xc_follow(c, offset, version);
            if (at < Removed) return at;
            throw new InvalidOperationException(
                c == Nothing ? "XBuffer: there is nothing here (TryGetValue returned false)" :
                c->core == null ? "XBuffer: the buffer of this view is disposed" :
                at == Removed ? "XBuffer: the element of this view was removed" :
                "XBuffer: the content of this view was replaced; take it from Root again");
        }

        // The block of views that name nothing.
        internal static readonly XCtl* Nothing = MakeNothing();
        static XCtl* MakeNothing() {
            var c = (XCtl*)Marshal.AllocHGlobal(sizeof(XCtl));
            *c = default;
            c->version = 1;
            return c;
        }

        // ---- calls into the core; `head` is a container head's offset ----

        static uint Done(XCtl* c, uint result) {
            if (result == Failed) ThrowFailed(c);
            return result;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        static void ThrowFailed(XCtl* c) => throw new XBufferException((XError)c->error);

        // Room for one more element at `index`, zeroed; returns its offset.
        internal static uint Open(XCtl* c, XType* element, uint head, uint index) {
            if (index > ((XHead*)(c->image + head))->size) XThrow.Index();
            return Done(c, Native.xc_open(c, element, head, index));
        }

        // The same for a set or map entry that starts with a string key.
        internal static uint OpenText(XCtl* c, XType* element, uint head, uint index, ReadOnlySpan<byte> key) {
            fixed (byte* k = key) return Done(c, Native.xc_open_text(c, element, head, index, k, (uint)key.Length));
        }

        internal static void Remove(XCtl* c, XType* element, uint head, uint index) {
            if (index >= ((XHead*)(c->image + head))->size) XThrow.Index();
            Done(c, Native.xc_remove(c, element, head, index));
        }

        internal static void Reserve(XCtl* c, XType* element, uint head, int capacity) {
            if (capacity < 0) XThrow.Index();
            Done(c, Native.xc_reserve(c, element, head, (uint)capacity));
        }

        internal static void Assign(XCtl* c, XType* element, uint head, void* source, int count) =>
            Done(c, Native.xc_assign(c, element, head, source, (uint)count));

        internal static void Clear(XCtl* c, XType* type, uint head) => Done(c, Native.xc_clear(c, type, head));

        // Every container in the value at `offset` ends, its bytes become 0.
        internal static void Reset(XCtl* c, XType* type, uint offset) => Done(c, Native.xc_destroy(c, type, offset));

        internal static void SetText(XCtl* c, uint head, ReadOnlySpan<byte> text) {
            fixed (byte* t = text) Done(c, Native.xc_set_text(c, head, t, (uint)text.Length));
        }

        // The bytes of the string whose head is at `h`: in the head itself up to 10.
        [MethodImpl(XT.Inline)]
        internal static ReadOnlySpan<byte> Text(byte* h) {
            uint capacity = ((XHead*)h)->capacity;
            return (capacity >> 31) != 0
                ? new ReadOnlySpan<byte>(h, (int)(capacity >> 24) & 0x7F)
                : new ReadOnlySpan<byte>(h + ((XHead*)h)->delta, (int)((XHead*)h)->size);
        }
    }

    internal static class XThrow {
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Index() => throw new ArgumentOutOfRangeException("index");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Key() => throw new KeyNotFoundException("XBuffer: no such key; ask TryGetValue or ContainsKey first");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Alternative() => throw new InvalidOperationException("XBuffer: this one-of value holds another type; ask Is... first");
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void NaN() => throw new ArgumentException("XBuffer: NaN cannot be a key, it has no place in the order");
    }

    // The functions of the native core that the views use (csharp/native). A
    // failed call returns uint.MaxValue and leaves its reason in XCtl.error.
    internal static unsafe partial class Native {
#if (UNITY_IOS || UNITY_TVOS || UNITY_VISIONOS) && !UNITY_EDITOR
        const string Library = "__Internal";
#else
        const string Library = "xbuffer_core";
#endif
        const CallingConvention Call = CallingConvention.Cdecl;

        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_follow(XCtl* c, uint offset, uint version);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_open(XCtl* c, XType* element, uint head, uint index);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_open_text(XCtl* c, XType* element, uint head, uint index, byte* key, uint length);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_remove(XCtl* c, XType* element, uint head, uint index);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_reserve(XCtl* c, XType* element, uint head, uint capacity);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_assign(XCtl* c, XType* element, uint head, void* source, uint count);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_clear(XCtl* c, XType* type, uint head);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_destroy(XCtl* c, XType* type, uint offset);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_set_text(XCtl* c, uint head, byte* text, uint length);
    }
}
