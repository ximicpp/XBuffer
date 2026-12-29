using System;
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

// Views of a message with offsets: what C# does itself is to read, to write numbers, to add to a list that has room and to find
// keys. Everything else is a call. An experiment for docs/DESIGN.md, by hand and for one type of message.
namespace Offs {
[StructLayout(LayoutKind.Sequential)]
public unsafe struct Ctl {
    public byte* basis, lastBase;
    public uint near8, from8, room8, read, write, end, room, unused;
    public ulong chains;
    public Piece* last;
}
[StructLayout(LayoutKind.Sequential)]
public unsafe struct Piece { public Piece* before; public uint from, unused; }
[StructLayout(LayoutKind.Sequential)]
public struct Handle { public uint at, size; }

public static unsafe class N {
    const string L = "offsets_native";
    [DllImport(L)] public static extern Ctl* ob_new();
    [DllImport(L)] public static extern void ob_grow(Ctl* c, byte* h, uint stride);
    [DllImport(L)] public static extern void ob_reserve(Ctl* c, byte* h, uint stride, uint n);
    [DllImport(L)] public static extern void ob_text(Ctl* c, byte* t, byte* s, uint n);
    [DllImport(L, EntryPoint = "ob_text"), SuppressGCTransition] public static extern void ob_text_quick(Ctl* c, byte* t, byte* s, uint n);
    [DllImport(L), SuppressGCTransition] public static extern void ob_pop_unit(Ctl* c, byte* t);
    [DllImport(L)] public static extern void ob_clear_units(Ctl* c, byte* t);
    [DllImport(L)] public static extern void ob_clear_ints(Ctl* c, byte* t);
    [DllImport(L)] public static extern int ob_load(Ctl* c, byte* m, uint n, uint full);
    [DllImport(L)] public static extern byte* ob_bytes(Ctl* c, uint* n);
    [DllImport(L)] public static extern byte* ob_pack(Ctl* c, uint* n);
    [DllImport(L)] public static extern void ob_quests(Ctl* c);
    [DllImport(L)] public static extern void ob_nothing(Ctl* c);
    [DllImport(L, EntryPoint = "ob_nothing"), SuppressGCTransition] public static extern void ob_nothing_quick(Ctl* c);
}

public static unsafe class C {
    public const MethodImplOptions I = MethodImplOptions.AggressiveInlining;
    public static int Mode;     // text: 0 in C#, 1 quick call, 2 plain call
    [MethodImpl(I)] public static byte* Read(Ctl* c, byte* p, uint v) { if (c->read != v) Bad(); return p; }
    [MethodImpl(I)] public static byte* Write(Ctl* c, byte* p, uint v) { if (c->write != v) Bad(); return p; }
    [MethodImpl(MethodImplOptions.NoInlining)] public static void Bad() => throw new InvalidOperationException("the message has changed");
    [MethodImpl(MethodImplOptions.NoInlining)] public static void Index() => throw new ArgumentOutOfRangeException("index");

    // The bytes a handle names. Its state goes: 01 is an exact block.
    [MethodImpl(I)] public static byte* At(Ctl* c, uint at) {
        uint n = at >> 3;
        if (n < c->near8) return c->basis + (nuint)n * 8;
        uint there = n - c->from8;
        return there < c->room8 ? c->lastBase + (nuint)there * 8 : Far(c, at);
    }
    [MethodImpl(MethodImplOptions.NoInlining)] static byte* Far(Ctl* c, uint at) {
        at &= ~7u;
        var p = c->last;
        while (p != null && at < p->from) p = p->before;
        return p == null ? c->basis + at : (byte*)(p + 1) + (at - p->from);
    }
    // With room for one more, else null.
    [MethodImpl(I)] public static byte* Room(Ctl* c, uint at, uint size) {
        uint n = BitOperations.RotateRight(at, 3);
        byte* to;
        if (n < c->near8) to = c->basis + (nuint)n * 8;
        else {
            uint there = n - c->from8;
            if (there >= c->room8) return null;
            to = c->lastBase + (nuint)there * 8;
        }
        return size < *(uint*)(to - 8) ? to : null;
    }
}

public unsafe interface IView<V> where V : struct { V Make(Ctl* c, byte* p, uint v); int Stride { get; } }

public readonly unsafe struct Text {
    readonly Ctl* c; readonly byte* p; readonly uint v;
    [MethodImpl(C.I)] public Text(Ctl* c, byte* p, uint v) { this.c = c; this.p = p; this.v = v; }
    public ReadOnlySpan<byte> Utf8 {
        [MethodImpl(C.I)] get {
            byte* p = C.Read(c, this.p, v);
            uint at = ((Handle*)p)->at;
            if ((at & 2) != 0) return new ReadOnlySpan<byte>(p + 1, (int)(at >> 2 & 7));
            return new ReadOnlySpan<byte>(C.At(c, at), (int)((Handle*)p)->size);
        }
    }
    [MethodImpl(C.I)] public void Set(ReadOnlySpan<byte> s) {
        byte* p = C.Write(c, this.p, v);
        if (C.Mode == 0 && *(ulong*)p == 0 && SetNew(p, s)) return;
        SetCall(p, s);
    }
    // Into an empty text: in the handle, or a new block at the end.
    bool SetNew(byte* p, ReadOnlySpan<byte> s) {
        uint n = (uint)s.Length;
        if (n <= 7) {
            ulong w = 0;
            if (n != 0) {
                ref byte f = ref MemoryMarshal.GetReference(s);
                if (n >= 4) w = Unsafe.ReadUnaligned<uint>(ref f) | (ulong)Unsafe.ReadUnaligned<uint>(ref Unsafe.Add(ref f, n - 4)) << (int)(8 * (n - 4));
                else w = f | (ulong)Unsafe.Add(ref f, n >> 1) << (int)(8 * (n >> 1)) | (ulong)Unsafe.Add(ref f, n - 1) << (int)(8 * (n - 1));
                w = w << 8 | 2 | n << 2;
            }
            ((uint*)p)[0] = (uint)w;
            ((uint*)p)[1] = (uint)(w >> 32);
            return true;
        }
        uint bytes = n + 7 & ~7u;
        if (bytes > 256 || bytes > c->room - c->end || (c->chains >> (int)(bytes / 8 - 1) & 1) != 0) return false;
        uint at = c->end;
        c->end = at + bytes;
        s.CopyTo(new Span<byte>(C.At(c, at), (int)n));
        ((Handle*)p)->at = at | 1;
        ((Handle*)p)->size = n;
        return true;
    }
    [MethodImpl(MethodImplOptions.NoInlining)] void SetCall(byte* p, ReadOnlySpan<byte> s) {
        fixed (byte* f = s) if (C.Mode == 2) N.ob_text(c, p, f, (uint)s.Length); else N.ob_text_quick(c, p, f, (uint)s.Length);
    }
}
public readonly unsafe struct Unit : IView<Unit> {
    readonly Ctl* c; readonly byte* p; readonly uint v;
    [MethodImpl(C.I)] public Unit(Ctl* c, byte* p, uint v) { this.c = c; this.p = p; this.v = v; }
    [MethodImpl(C.I)] Unit IView<Unit>.Make(Ctl* c, byte* p, uint v) => new Unit(c, p, v);
    int IView<Unit>.Stride { [MethodImpl(C.I)] get => 28; }
    byte* r { [MethodImpl(C.I)] get => C.Read(c, p, v); }
    byte* w { [MethodImpl(C.I)] get => C.Write(c, p, v); }
    public ref uint id { [MethodImpl(C.I)] get => ref *(uint*)(r + 0); }
    public ref uint owner { [MethodImpl(C.I)] get => ref *(uint*)(r + 4); }
    public ref int x { [MethodImpl(C.I)] get => ref *(int*)(r + 8); }
    public ref int y { [MethodImpl(C.I)] get => ref *(int*)(r + 12); }
    public ref int hp { [MethodImpl(C.I)] get => ref *(int*)(r + 16); }
    public Text name { [MethodImpl(C.I)] get => new Text(c, p + 20, v); }
}
public readonly unsafe struct ListOf<V> where V : struct, IView<V> {
    readonly Ctl* c; readonly byte* p; readonly uint v;
    [MethodImpl(C.I)] public ListOf(Ctl* c, byte* p, uint v) { this.c = c; this.p = p; this.v = v; }
    public int Count { [MethodImpl(C.I)] get => (int)((Handle*)C.Read(c, p, v))->size; }
    public V this[int i] {
        [MethodImpl(C.I)] get {
            byte* h = C.Read(c, p, v);
            if ((uint)i >= ((Handle*)h)->size) C.Index();
            return default(V).Make(c, C.At(c, ((Handle*)h)->at) + (nint)i * default(V).Stride, v);
        }
    }
    [MethodImpl(C.I)] public V Add() {
        byte* h = C.Write(c, p, v);
        uint n = ((Handle*)h)->size;
        byte* to = C.Room(c, ((Handle*)h)->at, n);
        if (to == null) to = Grow(h);
        ((Handle*)h)->size = n + 1;
        to += (nuint)n * (uint)default(V).Stride;
        Unsafe.InitBlockUnaligned(to, 0, (uint)default(V).Stride);
        return default(V).Make(c, to, v);
    }
    [MethodImpl(MethodImplOptions.NoInlining)] byte* Grow(byte* h) { N.ob_grow(c, h, (uint)default(V).Stride); return C.At(c, ((Handle*)h)->at); }
    public void Clear() => N.ob_clear_units(c, C.Write(c, p, v));
    public void Pop() => N.ob_pop_unit(c, C.Write(c, p, v));
    public void Reserve(int n) => N.ob_reserve(c, C.Write(c, p, v), (uint)default(V).Stride, (uint)n);
    [MethodImpl(C.I)] public Enumerator GetEnumerator() => new Enumerator(this);
    public struct Enumerator {
        readonly ListOf<V> list; int next; uint size; byte* at;
        [MethodImpl(C.I)] internal Enumerator(ListOf<V> l) { list = l; next = 0; var h = (Handle*)C.Read(l.c, l.p, l.v); size = h->size; at = C.At(l.c, h->at) - default(V).Stride; }
        public V Current { [MethodImpl(C.I)] get => default(V).Make(list.c, at, list.v); }
        [MethodImpl(C.I)] public bool MoveNext() { at += default(V).Stride; return (uint)next++ < size; }
    }
}
public readonly unsafe struct Ints {
    readonly Ctl* c; readonly byte* p; readonly uint v;
    [MethodImpl(C.I)] public Ints(Ctl* c, byte* p, uint v) { this.c = c; this.p = p; this.v = v; }
    [MethodImpl(C.I)] public void Add(int value) {
        byte* h = C.Write(c, p, v);
        uint n = ((Handle*)h)->size;
        byte* to = C.Room(c, ((Handle*)h)->at, n);
        if (to == null) { Slow(h, value); return; }
        ((int*)to)[n] = value;
        ((Handle*)h)->size = n + 1;
    }
    [MethodImpl(MethodImplOptions.NoInlining)] void Slow(byte* h, int value) {
        N.ob_grow(c, h, 4);
        ((int*)C.At(c, ((Handle*)h)->at))[((Handle*)h)->size++] = value;
    }
    public void Clear() => N.ob_clear_ints(c, C.Write(c, p, v));
}
public readonly unsafe struct Quests {
    readonly Ctl* c; readonly byte* p; readonly uint v;
    [MethodImpl(C.I)] public Quests(Ctl* c, byte* p, uint v) { this.c = c; this.p = p; this.v = v; }
    public int this[uint key] {
        get {
            byte* h = C.Read(c, p, v);
            uint size = ((Handle*)h)->size;
            byte* data = C.At(c, ((Handle*)h)->at);
            uint* keys = (uint*)data;
            uint capacity = (((Handle*)h)->at & 1) != 0 ? size : *(uint*)(data - 8);
            nuint i = 0;
            for (uint n = size; n > 1;) {
                uint half = n >> 1;
                if (keys[i + half] <= key) i += half;
                n -= half;
            }
            if (size == 0 || keys[i] != key) C.Index();
            return *(int*)(data + (((nuint)capacity * 4 + 7) & ~(nuint)7) + i * 4);
        }
    }
}
public readonly unsafe struct World {
    readonly Ctl* c; readonly byte* p; readonly uint v;
    [MethodImpl(C.I)] public World(Ctl* c, byte* p, uint v) { this.c = c; this.p = p; this.v = v; }
    public ulong tick { [MethodImpl(C.I)] get => *(ulong*)C.Read(c, p, v); [MethodImpl(C.I)] set => *(ulong*)C.Write(c, p, v) = value; }
    public ListOf<Unit> units { [MethodImpl(C.I)] get => new ListOf<Unit>(c, p + 8, v); }
    public Ints scores { [MethodImpl(C.I)] get => new Ints(c, p + 16, v); }
    public Quests quests { [MethodImpl(C.I)] get => new Quests(c, p + 24, v); }
}
public unsafe class Message {
    readonly Ctl* c = N.ob_new();
    public Ctl* Control => c;
    public World Root { [MethodImpl(C.I)] get => new World(c, c->basis + 32, c->read); }
    public void Load(byte[] m, bool full) { fixed (byte* f = m) if (N.ob_load(c, f, (uint)m.Length, full ? 1u : 0) == 0) throw new Exception("refused"); }
    public ReadOnlySpan<byte> Bytes() { uint n; byte* b = N.ob_bytes(c, &n); return new ReadOnlySpan<byte>(b, (int)n); }
    public ReadOnlySpan<byte> Pack() { uint n; byte* b = N.ob_pack(c, &n); return new ReadOnlySpan<byte>(b, (int)n); }
}
}
