using System;

namespace XBufferNet {
    // The names and numbers of the C++ XErrc (xbuffer/status.hpp): the logs of both ends compare directly.
    public enum XError {
        Ok = 0,
        OverLimit = 1,
        NoMemory = 2,
        Busy = 3,           // the buffer is inside its own transaction
        Refused = 4,
        NoSpace = 5,
        WrongType = 6,      // another message, another version of its fields, or no XBuffer message
        NotCompact = 7,     // Borrow was used for an untrusted link: the sender has to use Pack
        Damaged = 8,        // not a whole message, or on an untrusted link not what Pack writes
        Misaligned = 9,
        NeedWhole = 10,     // a delta that does not follow from what the receiver holds
        OtherLibrary = 255, // Attach: C++ has another version of XBuffer, or only one side has AddressSanitizer
        Unspecified = 256,
    }

    // A call that is not expected to fail has failed. Receiving returns an XError instead.
    public sealed class XBufferException : Exception {
        public XError Error { get; }
        public XBufferException(XError error) : base("XBuffer: " + Text(error)) { Error = error; }
        public XBufferException(string message) : base(message) { Error = XError.Unspecified; }

        static string Text(XError error) => error switch {
            XError.OverLimit => "the message is larger than the limit",
            XError.NoMemory => "there is not enough memory; nothing has changed",
            XError.Busy => "the buffer is inside its own transaction; nothing has changed",
            XError.WrongType => "this is another message, or another version of it",
            XError.OtherLibrary => "C++ and C# use different versions of XBuffer; build both from the same one",
            _ => error.ToString(),
        };
    }
}
