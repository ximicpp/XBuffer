using System;
using System.ComponentModel;

namespace XBufferNet {
    // A view: a small value {control block, offset, version}, in this order
    // (XPlace), that names one string, container or record in a buffer. Copy
    // it freely. It follows its element when the buffer changes shape, and
    // throws InvalidOperationException once the element is gone. The members
    // are for generated code; they are constants of the type, asked of
    // default(V).
    [EditorBrowsable(EditorBrowsableState.Never)]
    public unsafe interface IXView<V> where V : struct {
        V At(XCtl* c, uint offset, uint version);
        int Stride { get; }     // sizeof and alignof of the C++ type
        int Align { get; }
        XTypeRef Type { get; }
    }

    // The root of a message.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public interface IXRoot {
        string SchemaName { get; }
        ulong SchemaHash { get; }                   // the fingerprint in the wire header
        ulong TypeId { get; }
        ReadOnlySpan<ulong> NameDigests { get; }    // of the field names, from the family's first version to this one
    }
}
