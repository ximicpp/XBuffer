using System;

namespace XBufferNet {
    // What went wrong: the names and numbers of the C++ XErrc
    // (xbuffer_error.hpp), so the logs of both ends compare directly.
    public enum XError {
        Ok = 0,
        // Wire framing.
        BadMagic = 1,                 // not an XBuffer wire
        UnsupportedVersion = 2,       // another wire format version
        Truncated = 3,                // shorter than the wire header
        UnsupportedFlags = 4,
        RootTypeMismatch = 5,
        SchemaMismatch = 6,
        SizeMismatch = 7,             // the used size or a section length disagrees with the header
        RootOffsetOutOfBounds = 8,
        InvalidExtentTable = 9,
        IncompleteInput = 10,
        DeltaBaseMismatch = 11,       // a delta for another state than the replica holds (ask for a key delta)
        // Content.
        InvalidPayload = 32,          // the full check refused the content
        RootMismatch = 33,
        InvalidPayloadHeader = 34,
        DigestMismatch = 35,          // a delta's result differs from the sender's digest
        // Limits and resources.
        CapacityExceeded = 64,        // more than the maximum capacity
        OutOfStorage = 65,
        HostAllocationFailed = 66,
        // Usage.
        InvalidArgument = 96,
        InvalidState = 97,
        LengthError = 98,
        NoRoot = 99,
        Borrowed = 100,
        Stale = 101,
        OutOfRange = 102,
        Aborted = 103,
        Unspecified = 255,
    }

    // A change that could not be made (the buffer is at its maximum
    // capacity), or a set-up mistake. Receiving returns an XError instead.
    public sealed class XBufferException : Exception {
        public XError Error { get; }
        public XBufferException(XError error) : base("XBuffer: " + error + Hint(error)) { Error = error; }
        public XBufferException(string message) : base(message) { Error = XError.Unspecified; }

        static string Hint(XError error) => error != XError.CapacityExceeded ? "" :
            ": this needs more than the maximum capacity of the buffer; pass a larger maximumCapacity when you " +
            "make the buffer, or remove something first";
    }
}
