using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // One message of type R in native memory, which the program reads and changes through Root and sends without a serialization
    // step. It has the same memory as XBuffer<R> in C++, and both languages can work on one message: Address and Attach.
    //
    // References, views and spans end when the buffer is sent or received into, and when a transaction begins and ends (all calls
    // below but Pack and the sizes). Those of an element also end when its list or map grows or changes in front of it. A view that
    // has ended throws; a `ref` or a Span is not looked at again. docs/CSHARP.md
    //
    // One thread at a time may change a buffer; while nobody does, any number may read it. Dispose frees the memory; there is no
    // finalizer. Calls that are not expected to fail throw XBufferException, receiving (XReceiver) returns an XError, and wrong use
    // throws InvalidOperationException.
    public sealed unsafe class XBuffer<R> : IDisposable where R : unmanaged, IXView<R>, IXMessage {
        XCtl* control;              // never null
        XCtl* incoming;             // for a message that is arriving, see XReceiver.Prepare
        byte* packed;               // of the last Pack
        int packedRoom;
        XMemory borrowed;
        readonly bool attached, watched;
        readonly XLeak leak;

        // The content is that of a new message in C++. It takes memory when Root is used first. The limit counts when it is sent.
        public XBuffer(int limit = int.MaxValue) : this(Made(limit), false) { }
        static XCtl* Made(int limit) {
            ArgumentOutOfRangeException.ThrowIfNegative(limit);
            XCtl* c = Native.xc_new(XMessage<R>.P, (uint)limit);
            if (c == null) XThrow.Failed(XError.NoMemory);
            return c;
        }
        XBuffer(XCtl* c, bool attached) {
            control = c;
            this.attached = attached;
            watched = XChecks.Enabled && Native.xc_start_checks(c) == XError.Ok;
            leak = XLeak.Watch(typeof(XBuffer<R>));
        }

        // The message of an XShared<R> in C++, by its address(); or of another XBuffer<R> here, by its Address. It is the same
        // memory, and it stays with its owner: after the owner has given it back, everything here throws.
        public static XBuffer<R> Attach(nint address) {
            if (address == 0) throw new ArgumentNullException(nameof(address));
            XError error = Native.xc_attach((void*)address, XMessage<R>.P);
            if (error != XError.Ok) XThrow.Failed(error);
            return new XBuffer<R>((XCtl*)address, true);
        }
        // For XBuffer<R>::from() in C++. Valid until Dispose.
        public nint Address => (nint)Live;

        // Views and attached buffers throw from now on. Of an attached buffer only this object ends.
        public void Dispose() {
            XCtl* c = control;
            if (c == XCtl.Disposed) return;
            if (watched) Native.xc_stop_checks(c);
            if (attached) {
                Native.xc_detach(c);
            } else if (Native.xc_free(c) is var error and not XError.Ok) {
                if (watched) Native.xc_start_checks(c);
                XThrow.Failed(error);
            }
            control = XCtl.Disposed;
            if (incoming != null) Native.xc_free(incoming);
            incoming = null;
            NativeMemory.Free(packed);
            packed = null;
            packedRoom = 0;
            XLeak.Disposed(leak);
        }

        internal bool Watched => watched;
        internal XCtl* Live {
            [MethodImpl(XT.Inline)]
            get {
                XCtl* c = control;
                if (c->enter == XCtl.Gone) XThrow.Disposed();
                return c;
            }
        }

        // The content, to be read and changed.
        public R Root {
            [MethodImpl(XT.Inline)]
            get {
                XCtl* c = control;
                if (c->enter != 0) ComeIn(c);
                return R.At(c, c->first + XCtl.Header, c->current);
            }
        }
        [MethodImpl(MethodImplOptions.NoInlining)]
        static void ComeIn(XCtl* c) {
            switch (c->enter) {
                case XCtl.Empty: Done(Native.xc_take_memory(c)); break;
                case XCtl.Untouched: c->enter = 0; break;   // several threads that read can do this at once
                case XCtl.Gone: XThrow.Disposed(); break;
            }
        }

        // ---- sending

        // The message as it lies in memory, without a copy: between servers that trust each other, and for a peer that goes on
        // changing the message. Valid until the next change.
        public ReadOnlySpan<byte> Borrow() {
            XError error = TryBorrow(out var message);
            if (error != XError.Ok) XThrow.Failed(error);
            return message;
        }
        // OverLimit: the message is larger than the limit, however it is laid out. It is there all the same.
        public XError TryBorrow(out ReadOnlySpan<byte> message) {
            byte* start;
            uint bytes;
            XError error = Native.xc_borrow(Live, &start, &bytes);
            message = new ReadOnlySpan<byte>(start, (int)bytes);
            return error;
        }
        // For Socket.SendAsync, which takes no span. It makes no garbage: a later call gives the same object other bytes.
        public ReadOnlyMemory<byte> BorrowMemory() => XMemory.Of(ref borrowed, control, Borrow());

        // The compact form: the smallest, for players, for storage and for all untrusted links. Valid until the next Pack of this
        // buffer. It does not change the content.
        public ReadOnlySpan<byte> Pack() {
            XCtl* c = Live;
            uint bytes = (uint)packedRoom;
            XError error = Native.xc_pack_into(c, packed, &bytes);
            if (error == XError.NoSpace) {
                NativeMemory.Free(packed);
                packed = null;
                packedRoom = 0;
                int room = (int)Math.Min(PackRoom * 5L / 4, int.MaxValue);
                packed = (byte*)NativeMemory.Alloc((nuint)room);
                packedRoom = room;
                bytes = (uint)room;
                error = Native.xc_pack_into(c, packed, &bytes);
            }
            Done(error);
            return new ReadOnlySpan<byte>(packed, (int)bytes);
        }
        // Into memory of the program. NoSpace: `bytes` says how much is needed; PackRoom is always enough. OverLimit: the message
        // is there, but larger than the limit.
        public XError TryPack(Span<byte> to, out int bytes) {
            uint size = (uint)to.Length;
            XError error;
            fixed (byte* t = to) error = Native.xc_pack_into(Live, t, &size);
            bytes = (int)size;
            return error;
        }
        public int PackRoom => (int)Math.Min((long)SizeBytes + 32, int.MaxValue);

        // What a message gives up is used again, but not all of it. Borrow sees to it that this does not become too much; a program
        // that only packs calls this after each round of changes.
        public void Tidy() {
            XError error = Native.xc_tidy(Live);
            if (error != XError.OverLimit) Done(error);
        }

        // ---- transactions

        // What `change` does to the content counts as a whole or not at all: it is undone if `change` returns false, which is the
        // result then, or throws, or if the message has become larger than the limit. Nothing has to be named. A static function
        // with a state (a tuple, a span) makes no garbage. The views from before end, and so do those that `change` had.
        public bool Transact(Func<R, bool> change) => IsKept(TryTransact(change));
        public bool Transact<S>(S state, Func<R, S, bool> change) where S : allows ref struct => IsKept(TryTransact(state, change));
        // Ok, Refused (by `change`), OverLimit or NoMemory; or Busy inside a transaction of this buffer: then `change` is not called.
        public XError TryTransact(Func<R, bool> change) => Transact(null, change);
        public XError TryTransact<S>(S state, Func<R, S, bool> change) where S : allows ref struct => Transact(null, state, change);

        internal static bool IsKept(XError error) {
            if (error == XError.Refused) return false;
            Done(error);
            return true;
        }
        internal XError Transact(void* sender, Func<R, bool> change) {
            ArgumentNullException.ThrowIfNull(change);
            return Transact(sender, change, static (root, change) => change(root));
        }
        [SkipLocalsInit]
        internal XError Transact<S>(void* sender, S state, Func<R, S, bool> change) where S : allows ref struct {
            ArgumentNullException.ThrowIfNull(change);
            ulong* memory = stackalloc ulong[Native.Transaction / sizeof(ulong)];
            XSaved saved;
            XError error = Native.xc_begin_transaction(Live, sender, memory, &saved);
            if (error != XError.Ok) return error;
            saved.c = control;
            saved.before = XSaved.last;
            XSaved.last = &saved;
            bool keep = false;
            try {
                keep = change(Root, state);
            } finally {
                XSaved.last = saved.before;
                error = Native.xc_end_transaction(memory, keep ? 1u : 0u);
            }
            return error;
        }

        // ---- the whole content

        public void CopyFrom(XBuffer<R> other) => Done(Native.xc_copy(Live, other.Live));
        public void Clear() => Done(Native.xc_clear(Live));     // the content of a new message; the memory stays
        public void Reserve(int bytes) {                        // room for a message of this size
            ArgumentOutOfRangeException.ThrowIfNegative(bytes);
            Done(Native.xc_reserve(Live, (uint)bytes));
        }
        public void SetLimit(int limit) {
            ArgumentOutOfRangeException.ThrowIfNegative(limit);
            Native.xc_set_limit(Live, (uint)limit);
        }

        public int SizeBytes => (int)Native.xc_size(Live);      // of the message so far, with what is dead
        public int MemoryBytes => (int)Native.xc_memory(Live);  // room for a message of this size; 0 without memory

        static void Done(XError error) {
            if (error != XError.Ok) XThrow.Failed(error);
        }

        // ---- receiving, see XReceiver

        internal XError Prepare(int bytes, int limit, out Span<byte> room) {
            ArgumentOutOfRangeException.ThrowIfNegative(bytes);
            XCtl* c = Live;
            if (incoming == null) incoming = Made(int.MaxValue);
            byte* place;
            XError error = Native.xc_prepare(incoming, c, (uint)bytes, (uint)limit, &place);
            room = error == XError.Ok ? new Span<byte>(place, bytes) : default;
            return error;
        }
        internal Memory<byte> Prepared(Span<byte> room) => XMemory.Of(ref borrowed, incoming, room);
        internal XError Commit(XBuffer<R> to, int bytes, uint untrusted, int limit) {
            ArgumentOutOfRangeException.ThrowIfNegative(bytes);
            if (incoming == null) return XError.Damaged;        // there was no Prepare
            return Native.xc_commit(incoming, to.Live, (uint)bytes, untrusted, (uint)limit);
        }
    }
}
