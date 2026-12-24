using System;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // Who sends what a buffer receives (the C++ XLink). It decides the check:
    // the full one for a client, for the others the header and a delta's
    // framing (docs/DEPLOYMENT.md says when that is enough).
    public enum XLink { ServerPeer, FromServer, FromClient }

    // One message of type R in native memory: received or created here, read
    // and changed through Root, and sent as Wire, without a serialization step.
    // Dispose frees the memory; there is no finalizer. A buffer belongs to one
    // thread at a time.
    //
    // Receiving returns an XError. A change that exceeds the maximum capacity
    // throws XBufferException, and wrong use throws InvalidOperationException.
    public sealed unsafe class XBuffer<R> : IDisposable where R : struct, IXView<R>, IXRoot {
        static readonly XTypeRef type = Native.Checked(default(R).Type);
        const uint RootAt = 40;     // behind the header (docs/WIRE_FORMAT.md)
        static int DefaultMaximum => IntPtr.Size == 8 ? 64 << 20 : 16 << 20;

        XCtl* control;
        readonly bool full;
        readonly XLeak leak;

        // A buffer that receives over `link`; it has no Root before the first
        // message. A sender that is a server raises the maximum when it has
        // outgrown it; for a client it is a limit. 0: 64 MiB, or 16 MiB in a
        // 32-bit process.
        public XBuffer(XLink link, int maximumCapacity = 0) : this(link == XLink.FromClient, maximumCapacity) { }

        // An empty message. What it may receive later gets the full check.
        public static XBuffer<R> Create(int maximumCapacity = 0) {
            var buffer = new XBuffer<R>(true, maximumCapacity);
            buffer.Reset();
            return buffer;
        }

        XBuffer(bool full, int maximumCapacity) {
            if (maximumCapacity < 0) throw new ArgumentOutOfRangeException(nameof(maximumCapacity));
            this.full = full || XChecks.Enabled;
            control = Native.xc_new(type.P, default(R).SchemaHash, default(R).TypeId,
                                    (uint)(maximumCapacity == 0 ? DefaultMaximum : maximumCapacity));
            if (control == null) throw new XBufferException(XError.HostAllocationFailed);
            leak = XLeak.Watch(typeof(XBuffer<R>));
        }

        // The memory goes back; views of this buffer throw from now on.
        public void Dispose() {
            if (control == null) return;
            Native.xc_free(control);
            control = null;
            XLeak.Disposed(leak);
        }

        XCtl* Live {
            [MethodImpl(XT.Inline)]
            get {
                if (control == null) XThrow.Disposed();
                return control;
            }
        }

        // The type's fingerprint, for both ends to compare at login.
        public static ulong SchemaHash => default(R).SchemaHash;

        public bool HasRoot => Live->rootEnd != 0;

        public R Root {
            [MethodImpl(XT.Inline)]
            get {
                var c = Live;
                if (c->rootEnd == 0) XThrow.NoRoot();
                return default(R).At(c, RootAt, c->version);
            }
        }

        // An empty message in place of the content.
        public void Reset() => Done((XError)Native.xc_reset(Live));

        // ---- receiving: a message that is refused leaves no Root ----

        // A copy of `wire`.
        public XError Load(ReadOnlySpan<byte> wire) {
            fixed (byte* w = wire) return (XError)Native.xc_load(Live, w, (uint)wire.Length, Full);
        }

        // Without a copy: read the message from the network into Prepare's
        // memory, then Commit it. Between the two there is no Root. Throws when
        // there is no room; compare a length that a client names first.
        public Span<byte> Prepare(int length) {
            if (length < 0) throw new ArgumentOutOfRangeException(nameof(length));
            var c = Live;
            byte* room = Native.xc_prepare(c, (uint)length, Full);
            if (room == null) throw new XBufferException((XError)c->error);
            return new Span<byte>(room, length);
        }
        public XError Commit(int length) {
            if (length < 0) throw new ArgumentOutOfRangeException(nameof(length));
            return (XError)Native.xc_commit(Live, (uint)length, Full);
        }

        // The next of the deltas one sender makes with one XDeltaBaseline. A
        // refused one changes nothing, except that a key delta leaves no Root;
        // after XError.DeltaBaseMismatch ask the sender for a new stream.
        // Views of the root's own fields stay valid, others end.
        public XError ApplyDelta(ReadOnlySpan<byte> delta) {
            fixed (byte* d = delta) return (XError)Native.xc_apply(Live, d, (uint)delta.Length, Full);
        }

        int Full => full ? 1 : 0;

        // ---- what the deltas changed (experimental) ----
        // Since the last ClearChanges, over all deltas applied since. Whatever
        // has another value than then, or is new, is reported, with the strings
        // and lists it holds; a little more may be, such as elements that an
        // insertion before them moved. Before the first ClearChanges, and after
        // a whole message or a key delta, everything is.

        // The positions of the changed elements of a list, set or map:
        //     foreach (int i in buffer.Changed(world.units)) Refresh(i, world.units[i]);
        // Elements that were removed are not among them: compare Count.
        public XChanges Changed<L>(L list) where L : unmanaged, IXView<L>, IXList {
            var c = Live;
            uint at = XPlace.In(c, list);
            var h = (XHead*)(c->image + at);
            return new XChanges(c, at + (uint)h->delta, default(L).Type.P->elem->size, h->size);
        }
        public XChanges Changed<T>(XArray<T> array) where T : unmanaged {
            var c = Live;
            return new XChanges(c, XPlace.In(c, array), sizeof(T), (uint)array.Length);
        }
        public XChanges Changed<V>(XArrayOf<V> array) where V : unmanaged, IXView<V> {
            var c = Live;
            return new XChanges(c, XPlace.In(c, array), default(V).Stride, (uint)array.Length);
        }

        // Whether anything in a record, string or container changed.
        public bool HasChanged<V>(V view) where V : unmanaged, IXView<V> {
            var c = Live;
            uint end;
            return Native.xc_changed(c, XPlace.In(c, view), (uint)default(V).Stride, 1, 0, &end) == 0;
        }

        // Everything is up to date: from here on, only what the next deltas
        // change is reported. The first call makes ApplyDelta keep track.
        public void ClearChanges() => Native.xc_clear_changes(Live);

        // ---- sending ----

        // The bytes to send, valid until the buffer changes. Most of the time
        // they are the message where it lies; one with much free space inside
        // is written again without it.
        public ReadOnlySpan<byte> Wire {
            get {
                var c = Live;
                if (c->rootEnd == 0) XThrow.NoRoot();
                if (XChecks.Enabled) CheckContent();
                uint bytes;
                byte* wire = Native.xc_wire(c, &bytes);
                if (wire == null) throw new XBufferException((XError)c->error);
                return new ReadOnlySpan<byte>(wire, (int)bytes);
            }
        }

        // What changed since the last delta made with `baseline`: the whole
        // content the first time, no bytes when nothing did. Valid until the
        // next delta made with it. `digest`: the receiver compares its result
        // with a digest of this content.
        public ReadOnlySpan<byte> SaveDelta(XDeltaBaseline baseline, bool digest = false) {
            if (baseline == null) throw new ArgumentNullException(nameof(baseline));
            var c = Live;
            if (c->rootEnd == 0) XThrow.NoRoot();
            if (XChecks.Enabled) CheckContent();
            uint bytes;
            byte* delta = Native.xc_save_delta(c, baseline.Live, digest ? 1 : 0, &bytes);
            if (delta == null) throw new XBufferException((XError)c->error);
            return new ReadOnlySpan<byte>(delta, (int)bytes);
        }

        void CheckContent() {
            if (Verify() != XError.Ok)
                throw new XBufferException("XBuffer: the content does not pass the full check; was a Span used after the buffer had changed?");
        }

        // ---- upkeep ----

        // The full check of the content as it is.
        public XError Verify() => (XError)Native.xc_verify(Live);

        // Lays the content out again without the free space that changes left.
        // A buffer that grows does it by itself when half of it is free; one
        // that shrank for good may be told to.
        public void Relayout() => Done((XError)Native.xc_relayout(Live));
        // Gives storage behind the content back to the system.
        public void ShrinkToFit() => Done((XError)Native.xc_shrink(Live));

        static void Done(XError error) {
            if (error != XError.Ok) throw new XBufferException(error);
        }
    }

    // The sender's side of one stream of deltas: what the receivers have so
    // far. All receivers of a stream get every delta of it.
    public sealed unsafe class XDeltaBaseline : IDisposable {
        void* state;
        readonly XLeak leak;

        public XDeltaBaseline() {
            state = New();
            leak = XLeak.Watch(typeof(XDeltaBaseline));
        }
        static void* New() {
            void* made = Native.xc_base_new();
            if (made == null) throw new XBufferException(XError.HostAllocationFailed);
            return made;
        }

        internal void* Live {
            get {
                if (state == null) throw new ObjectDisposedException(nameof(XDeltaBaseline));
                return state;
            }
        }

        // The next delta starts a new stream with the whole content, for a
        // receiver that joins or that lost one.
        public void Reset() {
            void* old = Live;
            state = New();
            Native.xc_base_free(old);
        }

        public void Dispose() {
            if (state == null) return;
            Native.xc_base_free(state);
            state = null;
            XLeak.Disposed(leak);
        }
    }
}
