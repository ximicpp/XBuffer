using System;

namespace XBufferNet {
    // The names and numbers of the C++ XErrc (xbuffer/status.hpp): the logs of both ends compare directly.
    public enum XError {
        Ok = 0,
        OverLimit = 1,      // Edit: done and kept, but the content is larger than the limit; else nothing changed
        NoMemory = 2,
        Busy = 3,           // the buffer is inside its own Edit, or a shared one inside a change of C++
        Refused = 4,
        NoSpace = 5,
        WrongType = 6,      // another message, another version of its fields, or no XBuffer message
        NotCompact = 7,     // an image came over an untrusted link: the sender has to use Pack
        Damaged = 8,        // not a whole message, or on an untrusted link not what Pack writes
        Misaligned = 9,
        NeedWhole = 10,     // a delta that does not follow from what the receiver holds
        Unspecified = 255,
    }

    // A call that is not expected to fail has failed. Receiving returns an XError instead.
    public sealed class XBufferException : Exception {
        public XError Error { get; }
        public XBufferException(XError error) : base("XBuffer: " + Text(error)) { Error = error; }
        internal XBufferException(XError error, string message) : base("XBuffer: " + message) { Error = error; }
        public XBufferException(string message) : base(message) { Error = XError.Unspecified; }

        static string Text(XError error) => error switch {
            XError.OverLimit => "this is more than the limit of the buffer; nothing has changed",
            XError.NoMemory => "there is not enough memory; nothing has changed",
            XError.Busy => "the buffer is inside its own Edit, or inside a change of C++; nothing has changed",
            XError.NeedWhole => "there is no delta before the first whole message",
            _ => error.ToString(),
        };
    }
}
