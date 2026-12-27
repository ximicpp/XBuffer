using System.ComponentModel;

namespace XBufferNet {
    // A view: a small value {control block, place, version} (XView) that names one string, container or record in a buffer. It
    // is valid until the buffer changes, inside an Edit until its container grows, shrinks or moves its elements. The members
    // are for generated code; they are constants of the type, asked of default(V).
    [EditorBrowsable(EditorBrowsableState.Never)]
    public unsafe interface IXView<V> where V : struct {
        V At(XCtl* c, byte* place, uint version);
        int Stride { get; }     // sizeof and alignof of the C++ type
        int Align { get; }
        XTypeRef Type { get; }
    }

    // A record without strings and containers is a C# value.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public interface IXValue {
        XTypeRef Type { get; }
    }

    // The root of a message.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public interface IXMessage {
        string Name { get; }
        ulong Fingerprint { get; }
        bool ToPlayers { get; }
    }
}
