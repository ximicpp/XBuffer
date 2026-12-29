using System;
using System.Collections.Generic;

namespace XBufferNet {
    // What both ends say when a connection opens: the messages that they exchange, and which version of them they know. Without
    // it the first message of another version is refused with WrongType. The C++ side: xbuffer/ext/handshake.hpp.
    //
    //     static readonly XHandshake Handshake = new XHandshake().Add<World>().Add<PlayerState>();
    public sealed unsafe class XHandshake {
        readonly List<IntPtr> messages = new List<IntPtr>();
        readonly List<string> names = new List<string>();

        public XHandshake Add<R>() where R : struct, IXView<R>, IXMessage {
            messages.Add((IntPtr)XMessage<R>.P);
            names.Add(default(R).Name);
            return this;
        }

        // What to send first.
        public byte[] Hello() {
            uint bytes = 0;
            fixed (IntPtr* m = messages.ToArray()) {
                Native.xc_hello((void**)m, (uint)messages.Count, null, &bytes);
                var hello = new byte[bytes];
                fixed (byte* h = hello) Native.xc_hello((void**)m, (uint)messages.Count, h, &bytes);
                return hello;
            }
        }

        // Compares the hello of the other end. WrongType: the two cannot exchange the messages in `different`. Damaged: this is
        // no hello. The bytes may come from anywhere.
        public XError Check(ReadOnlySpan<byte> hello, out string[] different) {
            var marks = new byte[messages.Count + 1];
            XError result;
            fixed (IntPtr* m = messages.ToArray())
            fixed (byte* h = hello, d = marks)
                result = Native.xc_check_hello((void**)m, (uint)messages.Count, h, (uint)hello.Length, d);
            var found = new List<string>();
            for (int i = 0; i < names.Count; ++i) {
                if (marks[i] != 0) found.Add(names[i]);
            }
            different = found.ToArray();
            return result;
        }
    }
}
