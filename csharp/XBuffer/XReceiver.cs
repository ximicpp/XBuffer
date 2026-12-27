using System;

namespace XBufferNet {
    // Who is at the other end. Untrusted: a client, or anybody else who can send what they like; every byte is checked, and only
    // the compact form (Pack) is taken. Trusted: another server of the same operator; only the header is looked at.
    public enum XLink { Untrusted, Trusted }

    // Takes messages from one kind of link. Those above the limit are refused. A message that is refused changes nothing.
    public readonly unsafe struct XReceiver {
        readonly int limit;
        readonly XLink link;

        public XReceiver(XLink link, int limit) {
            if (limit < 0) throw new ArgumentOutOfRangeException(nameof(limit));
            this.link = link;
            this.limit = limit;
        }
        public int Limit => limit;

        // How much is looked at: xbuffer::image::Care.
        uint Care => link != XLink.Trusted ? 2u : XChecks.Enabled ? 1u : 0u;

        // The bytes must not lie in the buffer itself.
        public XError Load<R>(XBuffer<R> buffer, ReadOnlySpan<byte> message) where R : struct, IXView<R>, IXMessage {
            fixed (byte* m = message) return Native.xc_load(buffer.Live, m, (uint)message.Length, Care, (uint)limit);
        }

        // Receiving without a copy: read the message from the network into `room`, then Commit it. `memory` lends its memory to
        // the message; until the Commit it is an empty message.
        public XError Prepare<R>(XBuffer<R> memory, int bytes, out Span<byte> room) where R : struct, IXView<R>, IXMessage {
            if (bytes < 0) throw new ArgumentOutOfRangeException(nameof(bytes));
            byte* place;
            XError error = Native.xc_prepare(memory.Live, (uint)bytes, (uint)limit, &place);
            room = error == XError.Ok ? new Span<byte>(place, bytes) : default;
            return error;
        }
        // Checks the message and hands it to `to`, which can be `memory` or another buffer. `bytes`: how many have come.
        public XError Commit<R>(XBuffer<R> memory, XBuffer<R> to, int bytes) where R : struct, IXView<R>, IXMessage {
            if (bytes < 0) throw new ArgumentOutOfRangeException(nameof(bytes));
            return Native.xc_commit(memory.Live, to.Live, (uint)bytes, Care);
        }
        public XError Commit<R>(XBuffer<R> memory, int bytes) where R : struct, IXView<R>, IXMessage =>
            Commit(memory, memory, bytes);
    }
}
