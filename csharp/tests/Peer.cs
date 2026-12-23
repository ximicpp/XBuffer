using System;
using System.Runtime.InteropServices;
using XBufferNet;

// The C++ library with the same type (native/peer.cpp).
internal sealed unsafe class Peer : IDisposable {
    const string Library = "xbuffer_peer";
    const CallingConvention Call = CallingConvention.Winapi;  // PEER_CALL
    [DllImport(Library, CallingConvention = Call)] static extern void* peer_new(uint maximum);
    [DllImport(Library, CallingConvention = Call)] static extern void peer_free(void* p);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_op(void* p, int op, int i, int j, int v, byte* text, int length);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_wire(void* p, int how, int* bytes);
    [DllImport(Library, CallingConvention = Call)] static extern ulong peer_digest(void* p);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_load(void* p, byte* wire, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_delta(void* p, int digest, int* bytes);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_apply(void* p, byte* delta, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_changes(void* p, byte* delta, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_error_name(int number);

    readonly void* p;
    internal Peer(int maximum = 1 << 26) { p = peer_new((uint)maximum); }
    public void Dispose() => peer_free(p);

    internal XError Edit(int op, int i, int j, int v, ReadOnlySpan<byte> text) {
        fixed (byte* t = text) return (XError)peer_op(p, op, i, j, v, t, text.Length);
    }
    internal ulong Digest => peer_digest(p);
    internal XError Load(ReadOnlySpan<byte> wire) {
        fixed (byte* w = wire) return (XError)peer_load(p, w, wire.Length);
    }
    internal XError Apply(ReadOnlySpan<byte> delta) {
        fixed (byte* d = delta) return (XError)peer_apply(p, d, delta.Length);
    }
    // What the delta that was applied last changed (peer.cpp, Told).
    internal string Changes(ReadOnlySpan<byte> delta) {
        fixed (byte* d = delta) return Marshal.PtrToStringAnsi((IntPtr)peer_changes(p, d, delta.Length));
    }

    internal enum Send { Dense, FreeRuns, Automatic }
    // These throw what the C# ones throw.
    internal ReadOnlySpan<byte> Wire(Send how = Send.Automatic) {
        int bytes;
        return Saved(peer_wire(p, (int)how, &bytes), bytes);
    }
    internal ReadOnlySpan<byte> Delta(bool digest) {
        int bytes;
        return Saved(peer_delta(p, digest ? 1 : 0, &bytes), bytes);
    }
    static ReadOnlySpan<byte> Saved(byte* data, int bytes) =>
        bytes >= 0 ? new ReadOnlySpan<byte>(data, bytes) : throw new XBufferException((XError)(-bytes));
    internal static string ErrorName(int number) => Marshal.PtrToStringAnsi((IntPtr)peer_error_name(number));
}

internal static class Test {
    internal static string Doing = "";      // what a failure is about
    internal static void Require(bool ok, string what) {
        if (!ok) throw new Exception(what + " (" + Doing + ")");
    }
    internal static void Throws<E>(Action action, string what) where E : Exception {
        try {
            action();
        } catch (E) {
            return;
        }
        Require(false, "no " + typeof(E).Name + ": " + what);
    }
}
