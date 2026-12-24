using System;
using System.ComponentModel;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // What the native core needs to know of a message type. The generated code
    // builds the tables once per type; they live in native memory for the rest
    // of the process. The layouts here are the core's (csharp/native).
    internal enum XKind { Plain, Char, Bool, String, Vector, Set, Map, Record }

    // How the keys of a set or a map are ordered.
    internal enum XScalar { None, I8, U8, I16, U16, I32, U32, I64, U64, F32, F64, Text, Optional }

    [StructLayout(LayoutKind.Sequential)]
    internal unsafe struct XType {
        public XKind kind;
        public int size, align;         // sizeof and alignof of the C++ type
        public XScalar order;           // a key type; also the key order of a set or map; Optional: an XOptionalOf
        public int check;               // 1: some byte patterns are invalid
        public int fieldCount;          // Record: the members a full check visits
        public int headCount;           // container heads inside one value, nested records flattened
        public XType* elem;             // Vector, Set: the element; Map: the entry, a Record
        public int* fieldAt;
        public XType** fieldType;
        public int* headAt;
        public XType** headType;
    }

    // A type table. Used by generated code only.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public readonly unsafe struct XTypeRef {
        internal readonly XType* P;
        internal XTypeRef(XType* p) { P = p; }
    }

    // The entry layout a map view computes; XT.Map compares it with C++.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public interface IXMapLayout {
        int EntrySize { get; }
        int ValueAt { get; }
    }

    // Builds type tables, and small checks. Used by generated code only.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public static unsafe class XT {
        public const MethodImplOptions Inline = MethodImplOptions.AggressiveInlining;

        public static readonly XTypeRef I8 = Scalar(1, XScalar.I8), U8 = Scalar(1, XScalar.U8),
            I16 = Scalar(2, XScalar.I16), U16 = Scalar(2, XScalar.U16), I32 = Scalar(4, XScalar.I32),
            U32 = Scalar(4, XScalar.U32), I64 = Scalar(8, XScalar.I64), U64 = Scalar(8, XScalar.U64),
            F32 = Scalar(4, XScalar.F32), F64 = Scalar(8, XScalar.F64);
        // C++ char: a vector of it gets no spare capacity when the core lays an image out.
        public static readonly XTypeRef Char = new XTypeRef(Make(XKind.Char, 1, 1));
        public static readonly XTypeRef Bool = MakeBool();
        public static readonly XTypeRef String = MakeString();

        // A value without containers and without bool; T is its C# type, and
        // its size and alignment must be the ones C++ has.
        public static XTypeRef Plain<T>(int size, int align) where T : unmanaged {
            CheckLayout<T>(size, align);
            return new XTypeRef(Make(XKind.Plain, size, align));
        }

        // A value without containers, but with a bool somewhere.
        public static XTypeRef Plain<T>(int size, int align, params (int at, XTypeRef type)[] fields) where T : unmanaged {
            CheckLayout<T>(size, align);
            return Record(size, align, fields);
        }

        // The element of a view that knows only T, for moves, not for checks:
        // whether T has a bool inside is known to the generated tables alone.
        internal static XTypeRef Element<T>() where T : unmanaged =>
            typeof(T) == typeof(XBool) ? Bool : new XTypeRef(Make(XKind.Plain, sizeof(T), AlignOf<T>()));

        // Sequential layout puts `value` where C++ would.
        struct Aligned<T> where T : unmanaged {
            public byte before;
            public T value;
        }
        static int AlignOf<T>() where T : unmanaged {
            Aligned<T> a;
            return (int)((byte*)&a.value - (byte*)&a);
        }

        public static XTypeRef Vector(XTypeRef element) => Container(XKind.Vector, element);

        public static XTypeRef Set(XTypeRef key) {
            var t = Container(XKind.Set, key);
            t.P->order = key.P->order;
            return t;
        }

        // Layout: the C# view of the map.
        public static XTypeRef Map<Layout>(XTypeRef key, XTypeRef value, int entrySize, int valueAt)
            where Layout : struct, IXMapLayout {
            CheckSize(typeof(Layout), default(Layout).EntrySize, entrySize);
            CheckSize(typeof(Layout), default(Layout).ValueAt, valueAt);
            return MapOf(key, value, entrySize, valueAt);
        }

        internal static XTypeRef MapOf(XTypeRef key, XTypeRef value, int entrySize, int valueAt) {
            var t = Container(XKind.Map, Record(entrySize, Math.Max(key.P->align, value.P->align), (0, key), (valueAt, value)));
            t.P->order = key.P->order;
            return t;
        }

        public static XTypeRef Array(XTypeRef element, int count) {
            var fields = new (int, XTypeRef)[count];
            for (int i = 0; i < count; ++i) fields[i] = (i * element.P->size, element);
            return Record(count * element.P->size, element.P->align, fields);
        }

        // Members in declaration order; those that need no check and hold no
        // container may be left out.
        public static XTypeRef Record(int size, int align, params (int at, XTypeRef type)[] fields) {
            var t = Make(XKind.Record, size, align);
            foreach (var (_, type) in fields) {
                t->fieldCount += type.P->check;
                t->headCount += type.P->headCount;
            }
            t->check = t->fieldCount != 0 ? 1 : 0;
            t->fieldAt = (int*)Alloc(t->fieldCount * sizeof(int));
            t->fieldType = (XType**)Alloc(t->fieldCount * sizeof(XType*));
            t->headAt = (int*)Alloc(t->headCount * sizeof(int));
            t->headType = (XType**)Alloc(t->headCount * sizeof(XType*));
            int f = 0, h = 0;
            foreach (var (at, type) in fields) {
                if (type.P->check != 0) {
                    t->fieldAt[f] = at;
                    t->fieldType[f++] = type.P;
                }
                for (int i = 0; i < type.P->headCount; ++i) {
                    t->headAt[h] = at + type.P->headAt[i];
                    t->headType[h++] = type.P->headType[i];
                }
            }
            return new XTypeRef(t);
        }

        // An XOptionalOf: the byte that says whether there is a value, then the value.
        public static XTypeRef Optional(int size, int align, XTypeRef value) {
            var t = Record(size, align, (align, value));
            t.P->order = XScalar.Optional;
            return t;
        }

        [MethodImpl(Inline)]
        public static void CheckIndex(int index, int length) {
            if ((uint)index >= (uint)length) XThrow.Index();
        }
        [MethodImpl(Inline)]
        public static void CheckAlternative(int held, int asked) {
            if (held != asked) XThrow.Alternative();
        }

        static void CheckLayout<T>(int size, int align) where T : unmanaged {
            CheckSize(typeof(T), sizeof(T), size);
            CheckSize(typeof(Aligned<T>), AlignOf<T>(), align);
        }
        internal static void CheckSize(Type type, int here, int cpp) {
            if (here != cpp)
                throw new XBufferException("XBuffer: " + type + " takes " + here + " bytes here and " + cpp +
                                           " in C++; generate the C# code again from the current C++ types");
        }

        static byte* Alloc(int bytes) {
            var p = (byte*)Marshal.AllocHGlobal(Math.Max(bytes, 1));
            for (int i = 0; i < bytes; ++i) p[i] = 0;
            return p;
        }

        static XType* Make(XKind kind, int size, int align) {
            var t = (XType*)Alloc(sizeof(XType));
            t->kind = kind;
            t->size = size;
            t->align = align;
            return t;
        }

        static XTypeRef Scalar(int size, XScalar order) {
            var t = Make(XKind.Plain, size, size);
            t->order = order;
            return new XTypeRef(t);
        }

        static XTypeRef MakeBool() {
            var t = Make(XKind.Bool, 1, 1);
            t->order = XScalar.U8;
            t->check = 1;
            return new XTypeRef(t);
        }

        static XTypeRef MakeString() {
            var t = Head(XKind.String);
            t->order = XScalar.Text;
            return new XTypeRef(t);
        }

        static XTypeRef Container(XKind kind, XTypeRef element) {
            var t = Head(kind);
            t->elem = element.P;
            return new XTypeRef(t);
        }

        // A container head: its own only head, at 0.
        static XType* Head(XKind kind) {
            var t = Make(kind, sizeof(XHead), 4);
            t->check = 1;
            t->headCount = 1;
            t->headAt = (int*)Alloc(sizeof(int));
            t->headType = (XType**)Alloc(sizeof(XType*));
            t->headType[0] = t;
            return t;
        }
    }
}
