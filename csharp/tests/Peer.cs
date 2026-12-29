using System;
using System.Runtime.InteropServices;
using System.Text;
using XBufferNet;

// The C++ library with the same message (native/peer.cpp).
internal sealed unsafe class Peer : IDisposable {
    const string Library = "xbuffer_peer";
    const CallingConvention Call = CallingConvention.Winapi;  // PEER_CALL
    [DllImport(Library, CallingConvention = Call)] static extern void* peer_new(uint limit);
    [DllImport(Library, CallingConvention = Call)] static extern void peer_free(void* p);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_edit(void* p, int* changes, int count, byte* texts);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_borrow(void* p, int* bytes);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_pack(void* p, int* bytes);
    [DllImport(Library, CallingConvention = Call)] static extern ulong peer_digest(void* p, int follower);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_next(void* p, int* bytes);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_apply(void* p, byte* frame, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_load(void* p, int trusted, int inPlace, byte* message, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_hello(byte* to, int room);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_check_hello(byte* hello, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_error_name(int number);

    readonly void* p;
    internal Peer(int limit = int.MaxValue) { p = peer_new((uint)limit); }
    public void Dispose() => peer_free(p);

    internal XError Edit(ReadOnlySpan<Change> changes, ReadOnlySpan<byte> texts) {
        fixed (Change* c = changes)
        fixed (byte* t = texts) return (XError)peer_edit(p, (int*)c, changes.Length, t);
    }
    internal ReadOnlySpan<byte> Borrow() {
        int bytes;
        byte* image = peer_borrow(p, &bytes);
        return new ReadOnlySpan<byte>(image, bytes);
    }
    internal ReadOnlySpan<byte> Pack() {
        int bytes;
        byte* message = peer_pack(p, &bytes);
        return new ReadOnlySpan<byte>(message, bytes);
    }
    internal ulong Digest => peer_digest(p, 0);
    // The next delta of the C++ buffer; and a delta of C# for a C++ buffer that follows it.
    internal ReadOnlySpan<byte> Next() {
        int bytes;
        byte* frame = peer_next(p, &bytes);
        return new ReadOnlySpan<byte>(frame, bytes);
    }
    internal XError Apply(ReadOnlySpan<byte> frame) {
        fixed (byte* f = frame) return (XError)peer_apply(p, f, frame.Length);
    }
    internal ulong FollowerDigest => peer_digest(p, 1);
    internal XError Load(XLink link, ReadOnlySpan<byte> message, bool inPlace = false) {
        fixed (byte* m = message) return (XError)peer_load(p, link == XLink.Trusted ? 1 : 0, inPlace ? 1 : 0, m, message.Length);
    }

    internal static byte[] Hello() {
        var hello = new byte[peer_hello(null, 0)];
        fixed (byte* h = hello) peer_hello(h, hello.Length);
        return hello;
    }
    internal static XError CheckHello(ReadOnlySpan<byte> hello) {
        fixed (byte* h = hello) return (XError)peer_check_hello(h, hello.Length);
    }
    internal static string ErrorName(int number) => Marshal.PtrToStringAnsi((IntPtr)peer_error_name(number));
}

// One change, as peer_edit takes it.
[StructLayout(LayoutKind.Sequential)]
internal struct Change {
    internal int op, i, j, v, length;
}

internal static class Test {
    [ThreadStatic] internal static string Doing;    // what a failure is about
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
