using System;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // What a sender wrote.
    public readonly unsafe ref struct XDeltaFrame {
        public readonly ReadOnlySpan<byte> Bytes;   // valid until the next call of the sender
        public readonly bool IsWhole;               // it starts from nothing
        public readonly bool IsEmpty;               // it carries no change: sending it is optional

        internal XDeltaFrame(XFrame frame) {
            Bytes = new ReadOnlySpan<byte>(frame.start, (int)frame.bytes);
            IsWhole = frame.whole != 0;
            IsEmpty = frame.empty != 0;
        }
    }

    // Sends the bytes of a message that changed since the last frame, to receivers that trust the sender. One per buffer and
    // audience; it holds a copy of the content that they have. The C++ side: xbuffer/ext/delta.hpp.
    public sealed unsafe class XDeltaSender<R> : IDisposable where R : unmanaged, IXView<R>, IXMessage {
        void* sender;
        readonly XLeak leak;

        public XDeltaSender() {
            sender = Native.xc_new_sender();
            if (sender == null) XThrow.Failed(XError.NoMemory);
            leak = XLeak.Watch(typeof(XDeltaSender<R>));
        }
        public void Dispose() {
            if (sender == null) return;
            XError error = Native.xc_free_sender(sender);
            if (error != XError.Ok) XThrow.Failed(error);
            sender = null;
            XLeak.Disposed(leak);
        }
        void* Live {
            get {
                if (sender == null) XThrow.Disposed();
                return sender;
            }
        }

        // What changed since the last call; the first frame is whole. It ends views, as XBuffer.Borrow. If it throws, nothing is
        // lost: call again. After OverLimit the next frame is whole.
        public XDeltaFrame Next(XBuffer<R> buffer) {
            XError error = TryNext(buffer, out var frame);
            if (error == XError.OverLimit) Restart();
            if (error != XError.Ok) XThrow.Failed(error);
            return frame;
        }
        // OverLimit: the message is larger than the limit of the buffer. The frame is there all the same, and the next one follows
        // from it: send it, or call Restart.
        public XError TryNext(XBuffer<R> buffer, out XDeltaFrame frame) {
            XFrame made = default;
            XError error = Native.xc_next(Live, buffer.Live, &made);
            frame = error is XError.Ok or XError.OverLimit ? new XDeltaFrame(made) : default;
            return error;
        }
        // For a receiver that joins: the content as of the last Next. The other receivers do not notice. Throws (NeedWhole) if
        // there was no Next yet, or none since Restart.
        public XDeltaFrame Whole() {
            XFrame frame;
            XError error = Native.xc_whole(Live, &frame);
            if (error != XError.Ok) XThrow.Failed(error);
            return new XDeltaFrame(frame);
        }
        // A receiver reported NeedWhole: the next frame is whole, for all receivers.
        public void Restart() => Native.xc_restart(Live);

        // XBuffer.Transact for the buffer that this one sends. If the program has changed it only in this way since the last Next,
        // and has not used its Root, then the next Next compares what `change` looked at and not the whole message.
        public bool Transact(XBuffer<R> buffer, Func<R, bool> change) => XBuffer<R>.IsKept(TryTransact(buffer, change));
        public bool Transact<S>(XBuffer<R> buffer, S state, Func<R, S, bool> change) where S : allows ref struct =>
            XBuffer<R>.IsKept(TryTransact(buffer, state, change));
        public XError TryTransact(XBuffer<R> buffer, Func<R, bool> change) => buffer.Transact(Live, change);
        public XError TryTransact<S>(XBuffer<R> buffer, S state, Func<R, S, bool> change) where S : allows ref struct =>
            buffer.Transact(Live, state, change);
    }

    // Applies the frames of one sender to one buffer, in their order. It has no memory of its own. For trusted links only.
    public sealed unsafe class XDeltaReceiver<R> where R : unmanaged, IXView<R>, IXMessage {
        XStream stream;

        // If the result is not Ok, the buffer is as before. NeedWhole: a frame is missing, it belongs to another stream, or the
        // buffer was changed in between; ask the sender to Restart. The program may only read this buffer: XChecks ends it if it
        // has written there.
        public XError Apply(XBuffer<R> buffer, ReadOnlySpan<byte> frame, int limit) {
            ArgumentOutOfRangeException.ThrowIfNegative(limit);
            fixed (XStream* s = &stream)
            fixed (byte* f = frame) {
                return Native.xc_apply(buffer.Live, s, f, (uint)frame.Length, (uint)limit, buffer.Watched ? 1u : 0u);
            }
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    internal unsafe struct XFrame {
        internal byte* start;
        internal uint bytes;
        internal byte whole, empty;
    }
    [StructLayout(LayoutKind.Sequential)]
    internal struct XStream {
        internal ulong id, start, hash;
        internal uint next, used;
    }
}
