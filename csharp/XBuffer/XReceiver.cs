using System;

namespace XBufferNet {
    // Who is at the other end. Untrusted: a client, or anybody else who can send what they like; every byte is checked, and only the
    // compact form (Pack) is taken. Trusted: another server of the same operator; only the header is looked at.
    public enum XLink { Untrusted, Trusted }

    // Takes messages from one kind of link. Those above the limit are refused. A message that is refused changes nothing.
    public readonly unsafe struct XReceiver {
        readonly int limit;
        readonly uint untrusted;

        public XReceiver(XLink link, int limit) {
            ArgumentOutOfRangeException.ThrowIfNegative(limit);
            untrusted = link != XLink.Trusted ? 1u : 0u;
            this.limit = limit;
        }
        public int Limit => limit;

        // The bytes must not lie in the buffer itself.
        public XError Load<R>(XBuffer<R> buffer, ReadOnlySpan<byte> message) where R : unmanaged, IXView<R>, IXMessage {
            fixed (byte* m = message) return Native.xc_load(buffer.Live, m, (uint)message.Length, untrusted, (uint)limit);
        }

        // Receiving without a copy: read the message from the network into `room`, then Commit it. `memory` gives its memory for it
        // and is an empty message until then.
        public XError Prepare<R>(XBuffer<R> memory, int bytes, out Span<byte> room) where R : unmanaged, IXView<R>, IXMessage =>
            memory.Prepare(bytes, limit, out room);
        // For Socket.ReceiveAsync, which takes no span.
        public XError PrepareMemory<R>(XBuffer<R> memory, int bytes, out Memory<byte> room) where R : unmanaged, IXView<R>, IXMessage {
            XError error = memory.Prepare(bytes, limit, out var span);
            room = error == XError.Ok ? memory.Prepared(span) : default;
            return error;
        }
        // Checks the message and hands it to `to`, which can be `memory` or another buffer. `bytes`: how many have come. If it is
        // refused, the bytes stay in `room`.
        public XError Commit<R>(XBuffer<R> memory, XBuffer<R> to, int bytes) where R : unmanaged, IXView<R>, IXMessage =>
            memory.Commit(to, bytes, untrusted, limit);
        public XError Commit<R>(XBuffer<R> memory, int bytes) where R : unmanaged, IXView<R>, IXMessage =>
            memory.Commit(memory, bytes, untrusted, limit);
    }
}
