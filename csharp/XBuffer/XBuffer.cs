using System;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // One message of type R in native memory: read through Root, changed inside Edit, and sent without a serialization step.
    // Dispose frees the memory; there is no finalizer. A buffer belongs to one thread at a time; as long as nobody changes it,
    // any number of threads may read it.
    //
    // Calls that are not expected to fail throw XBufferException, receiving (XReceiver) returns an XError, and wrong use
    // throws InvalidOperationException.
    public sealed unsafe class XBuffer<R> : IDisposable where R : struct, IXView<R>, IXMessage {
        XCtl* control;
        readonly XLeak leak;

        // The content is that of a new message in C++. The limit is compared with the size of the message after each Edit.
        public XBuffer(int limit = int.MaxValue) {
            if (limit < 0) throw new ArgumentOutOfRangeException(nameof(limit));
            control = Native.xc_new(XMessage<R>.P, (uint)limit, XChecks.Enabled ? 1u : 0u);
            if (control == null) XThrow.Failed(XError.NoMemory);
            leak = XLeak.Watch(typeof(XBuffer<R>));
        }
        XBuffer(XCtl* shared) {
            control = shared;
            leak = XLeak.Watch(typeof(XBuffer<R>));
        }

        // The buffer that a C++ program in this process holds as an XShared<T> (xbuffer/ext/share.hpp): `handle` is what its
        // handle() returns. Both sides read and change it where it is, one after the other, or one inside a change of the
        // other. What C++ does ends the views as an Edit does. Dispose lets go of the buffer, which stays with C++.
        public static XBuffer<R> Attach(IntPtr handle) {
            if (handle == IntPtr.Zero) throw new ArgumentNullException(nameof(handle));
            XError error;
            var c = Native.xc_attach(XMessage<R>.P, (void*)handle, XChecks.Enabled ? 1u : 0u, &error);
            if (c == null) XThrow.NotAttached(error, typeof(R).Name);
            return new XBuffer<R>(c);
        }

        // The memory goes back; views of this buffer throw from now on.
        public void Dispose() {
            var c = control;
            if (c == XCtl.Nothing) return;
            if (c->writing != 0) XThrow.Failed(XError.Busy);
            control = XCtl.Nothing;
            Native.xc_free(c);
            XLeak.Disposed(leak);
        }

        internal XCtl* Live {
            [MethodImpl(XT.Inline)]
            get {
                var c = control;
                if (c->ask != 0) XCtl.Ask(c);
                return c;
            }
        }

        // Valid until the buffer changes.
        public R Root {
            [MethodImpl(XT.Inline)]
            get => RootOf(Live);
        }
        [MethodImpl(XT.Inline)]
        static R RootOf(XCtl* c) => default(R).At(c, c->root, c->version);

        // The only place where the content can be changed: calls `change` with the root. Views taken before the Edit end when it
        // begins, and those taken inside when it ends; inside, a list ends the views of its elements when it gets or loses one.
        // OverLimit: the change is done, but the message is larger than the limit. An Edit of the same buffer inside `change` is
        // a part of this one. If `change` throws, what it has done until then stays.
        public XError Edit(Action<R> change) {
            if (change == null) throw new ArgumentNullException(nameof(change));
            return Edit(change, CallWithRoot);
        }
        static readonly Action<R, Action<R>> CallWithRoot = (root, change) => change(root);

        // The same without garbage: `change` is a static function, or a lambda that captures nothing, and gets the state.
        public XError Edit<S>(S state, Action<R, S> change) {
            if (change == null) throw new ArgumentNullException(nameof(change));
            var c = Live;
            if (c->writing != 0) {
                change(RootOf(c), state);
                return XError.Ok;
            }
            if (c->quiet != 0) XCtl.Begin(c);
            else Done(Native.xc_begin(c));
            // The finally block neither uses `c` nor does more than this: otherwise the JIT keeps `c` in memory, and calls the
            // block like a function each time.
            bool thrown = true;
            try {
                change(RootOf(c), state);
                thrown = false;
            } finally {
                if (thrown) End(control);
            }
            return End(c);
        }
        [MethodImpl(XT.Inline)]
        static XError End(XCtl* c) {
            if (c->untold == 0) return Native.xc_end(c);
            XCtl.End(c);
            return XError.Ok;
        }

        // ---- sending

        // The image as it lies in memory, without a copy: between servers that trust each other, and for a peer that goes on
        // changing the message. Valid until the buffer changes. It can have to join the content first: that ends views.
        public ReadOnlySpan<byte> Borrow() {
            var c = Live;
            uint bytes = c->sendable;
            if (bytes != 0 && c->writing == 0) return new ReadOnlySpan<byte>(c->root - XCtl.Header, (int)bytes);
            byte* image = Native.xc_borrow(c, &bytes);
            return Bytes(image, bytes);
        }
        // The compact form: the smallest, for players, for storage and for all untrusted links. Valid until the next Pack of
        // this buffer; it does not change the content.
        public ReadOnlySpan<byte> Pack() {
            uint bytes;
            byte* message = Native.xc_pack(Live, &bytes);
            return Bytes(message, bytes);
        }
        // False if it does not fit; then `bytes` says how much is needed. PackRoom is always enough.
        public bool TryPack(Span<byte> to, out int bytes) {
            uint size = (uint)to.Length;
            XError error;
            fixed (byte* t = to) error = Native.xc_pack_into(Live, t, &size);
            bytes = (int)size;
            if (error != XError.NoSpace) Done(error);
            return error == XError.Ok;
        }
        public int PackRoom => SizeBytes + 32;
        ReadOnlySpan<byte> Bytes(byte* start, uint bytes) {
            if (start == null) XThrow.Failed((XError)control->error);
            return new ReadOnlySpan<byte>(start, (int)bytes);
        }

        // ---- the whole content

        public void CopyFrom(XBuffer<R> other) => Done(Native.xc_copy(Live, other.Live));
        public void Clear() => Done(Native.xc_clear(Live));     // the content of a new message; the memory stays
        public void Reserve(int bytes) {                        // room for a message of this size
            if (bytes < 0) throw new ArgumentOutOfRangeException(nameof(bytes));
            Done(Native.xc_reserve(Live, (uint)bytes));
        }
        public void SetLimit(int limit) {
            if (limit < 0) throw new ArgumentOutOfRangeException(nameof(limit));
            Native.xc_set_limit(Live, (uint)limit);
        }

        public int SizeBytes => (int)Native.xc_size(Live);          // of the image
        public long MemoryBytes => (long)Native.xc_memory(Live);    // room for messages that it keeps

        static void Done(XError error) {
            if (error != XError.Ok) XThrow.Failed(error);
        }
    }
}
