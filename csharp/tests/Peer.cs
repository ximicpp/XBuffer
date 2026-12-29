using System;
using System.Runtime.InteropServices;
using System.Text;
using XBufferNet;

// The C++ library with the same message (native/peer.cpp).
internal sealed unsafe class Peer : IDisposable {
    const string Library = "xbuffer_peer";
    const CallingConvention Call = CallingConvention.Winapi;  // PEER_CALL
    [DllImport(Library, CallingConvention = Call)] static extern void* peer_new(uint limit);
    [DllImport(Library, CallingConvention = Call)] static extern void* peer_from(nint address);
    [DllImport(Library, CallingConvention = Call)] static extern void peer_start_ledger(nint address, int isChecked);
    [DllImport(Library, CallingConvention = Call)] static extern void peer_free(void* p);
    [DllImport(Library, CallingConvention = Call)] static extern nint peer_address(void* p);
    [DllImport(Library, CallingConvention = Call)] static extern void peer_change(void* p, Change* changes, int count, byte* texts);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_borrow(void* p, int* bytes, XError* error);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_pack(void* p, int* bytes, XError* error);
    [DllImport(Library, CallingConvention = Call)] static extern ulong peer_digest(void* p, int follower);
    [DllImport(Library, CallingConvention = Call)] static extern XError peer_begin(void* p);
    [DllImport(Library, CallingConvention = Call)] static extern XError peer_end(void* p, int keep);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_next(void* p, int* bytes, XError* error);
    [DllImport(Library, CallingConvention = Call)] static extern XError peer_apply(void* p, byte* frame, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_load(void* p, int trusted, int inPlace, byte* message, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_hello(byte* to, int room);
    [DllImport(Library, CallingConvention = Call)] static extern int peer_check_hello(byte* hello, int bytes);
    [DllImport(Library, CallingConvention = Call)] static extern byte* peer_error_name(int number);

    readonly void* p;
    internal Peer(int limit = int.MaxValue) { p = peer_new((uint)limit); }
    Peer(void* p) { this.p = p; }
    // The message of a buffer in C#; null if C++ does not take it.
    internal static Peer From(nint address) {
        void* p = peer_from(address);
        return p != null ? new Peer(p) : null;
    }
    public void Dispose() => peer_free(p);
    // For XBuffer<Kitchen>.Attach.
    internal nint Address => peer_address(p);
    // For buffers whose images are compared.
    internal static void SameLedgers(params nint[] addresses) {
        foreach (nint address in addresses) peer_start_ledger(address, XChecks.Enabled ? 1 : 0);
    }

    internal void Make(ReadOnlySpan<Change> changes, ReadOnlySpan<byte> texts) {
        fixed (Change* c = changes)
        fixed (byte* t = texts) peer_change(p, c, changes.Length, t);
    }
    internal XError Error;      // of the last Borrow, Pack or Next
    internal ReadOnlySpan<byte> Borrow() {
        int bytes;
        fixed (XError* e = &Error) return new ReadOnlySpan<byte>(peer_borrow(p, &bytes, e), bytes);
    }
    internal ReadOnlySpan<byte> Pack() {
        int bytes;
        fixed (XError* e = &Error) return new ReadOnlySpan<byte>(peer_pack(p, &bytes, e), bytes);
    }
    internal ulong Digest => peer_digest(p, 0);
    // A transaction of C++, in which C# can make some of the changes.
    internal XError Begin() => peer_begin(p);
    internal XError End(bool keep) => peer_end(p, keep ? 1 : 0);
    // The delta of this message; and what a receiver in C++ makes of those of C#.
    internal ReadOnlySpan<byte> Next() {
        int bytes;
        fixed (XError* e = &Error) return new ReadOnlySpan<byte>(peer_next(p, &bytes, e), bytes);
    }
    internal XError Apply(ReadOnlySpan<byte> frame) {
        fixed (byte* f = frame) return peer_apply(p, f, frame.Length);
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

// One change, as peer_change takes it.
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
