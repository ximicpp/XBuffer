using System;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // What Next or Whole wrote.
    public readonly unsafe ref struct XDeltaFrame {
        public readonly ReadOnlySpan<byte> Bytes;   // valid until the next call of the sender
        public readonly bool IsWhole;               // it starts from nothing
        public readonly bool IsEmpty;               // it carries no change: sending it is optional

        internal XDeltaFrame(in XFrame frame) {
            Bytes = new ReadOnlySpan<byte>(frame.start, (int)frame.bytes);
            IsWhole = frame.whole != 0;
            IsEmpty = frame.empty != 0;
        }
    }

    // Sends the bytes of a message that changed since the last frame, to receivers that trust the sender. One per buffer and
    // audience; it holds a copy of the content that they have. The C++ side: xbuffer/ext/delta.hpp.
    public sealed unsafe class XDeltaSender<R> : IDisposable where R : struct, IXView<R>, IXMessage {
        void* sender;
        readonly XLeak leak;

        public XDeltaSender() {
            sender = Native.xc_new_sender();
            if (sender == null) XThrow.Failed(XError.NoMemory);
            leak = XLeak.Watch(typeof(XDeltaSender<R>));
        }
        public void Dispose() {
            if (sender == null) return;
            Native.xc_free_sender(sender);
            sender = null;
            XLeak.Disposed(leak);
        }
        void* Live {
            get {
                if (sender == null) XThrow.Disposed();
                return sender;
            }
        }

        // What changed since the last call; the first frame is whole. If it throws, nothing is lost: call again. It can have to
        // join the content first, as XBuffer.Borrow: that ends views.
        public XDeltaFrame Next(XBuffer<R> buffer) {
            XFrame frame;
            XError error = Native.xc_next(Live, buffer.Live, &frame);
            if (error != XError.Ok) XThrow.Failed(error);
            return new XDeltaFrame(frame);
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
    }

    // Applies the frames of one sender to one buffer, in their order. It has no memory of its own. For trusted links only.
    public sealed unsafe class XDeltaReceiver<R> where R : struct, IXView<R>, IXMessage {
        XStream stream;

        // If the result is not Ok, the buffer is as before. NeedWhole: a frame is missing, it belongs to another stream, or the
        // buffer was changed in between; ask the sender to Restart.
        public XError Apply(XBuffer<R> buffer, ReadOnlySpan<byte> frame, int limit) {
            if (limit < 0) throw new ArgumentOutOfRangeException(nameof(limit));
            fixed (XStream* s = &stream)
            fixed (byte* f = frame) return Native.xc_apply(buffer.Live, s, f, (uint)frame.Length, (uint)limit);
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
        internal ulong id, change;
        internal uint next;
    }
}
