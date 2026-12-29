using System.ComponentModel;

namespace XBufferNet {
    // A view: a small value {control block, place, number} that names one string, container or record in a message. It is valid
    // until the buffer is sent, received into or laid out anew; that of an element also only until its container grows, shrinks or
    // moves it. For generated code only.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public unsafe interface IXView<V> where V : struct, IXView<V> {
        static abstract V At(XCtl* c, byte* place, uint number);
        static abstract int Stride { get; }     // sizeof and alignof of the C++ type
        static abstract int Align { get; }
        static abstract XTypeRef Type { get; }
    }

    // A record without containers, XOptional and padding is a struct in C# as well.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public interface IXValue {
        XTypeRef Type { get; }
    }

    // The root of a message.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public interface IXMessage {
        static abstract string Name { get; }
        static abstract ulong Fingerprint { get; }
        static abstract bool ToPlayers { get; }
    }
}
