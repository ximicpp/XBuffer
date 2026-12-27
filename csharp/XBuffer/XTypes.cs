using System;
using System.ComponentModel;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace XBufferNet {
    // The numbers of xbuffer::image::Kind.
    internal enum XKind : uint {
        Spare = 0, Unsigned = 1, Signed = 2, Floating = 3, Boolean = 4, Character = 5, UnsignedEnum = 6, SignedEnum = 7,
        String = 8, Vector = 9, Map = 10, Optional = 11, Record = 12, Array = 13,
    }

    // The structs of xbuffer_core.h.
    [StructLayout(LayoutKind.Sequential)]
    internal unsafe struct XField {
        public byte* name;
        public uint nameLength, offset;
        public void* type;
    }
    [StructLayout(LayoutKind.Sequential)]
    internal unsafe struct XDescription {
        public XKind kind;
        public uint size, align, count;
        public void* element, value;
        public XField* fields;
        public void* before, start;
    }
    [StructLayout(LayoutKind.Sequential)]
    internal struct XEntry {
        public uint size, value, signpost;
    }

    // A type of a message, as the native core knows it. Used by generated code only.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public readonly unsafe struct XTypeRef {
        internal readonly void* P;
        internal readonly byte* Start;      // the bytes of T{} in C++; null: all zero
        internal readonly int Size, Align;
        internal readonly bool Optional;    // it has an XOptional inside, without strings and containers around that
        internal XTypeRef(void* p, byte* start, int size, int align, bool optional) {
            P = p;
            Start = start;
            Size = size;
            Align = align;
            Optional = optional;
        }
    }

    // Describes types, and small checks. Used by generated code only.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public static unsafe class XT {
        public const MethodImplOptions Inline = MethodImplOptions.AggressiveInlining;

        public static readonly XTypeRef I8 = Scalar(XKind.Signed, 1), U8 = Scalar(XKind.Unsigned, 1),
            I16 = Scalar(XKind.Signed, 2), U16 = Scalar(XKind.Unsigned, 2), I32 = Scalar(XKind.Signed, 4),
            U32 = Scalar(XKind.Unsigned, 4), I64 = Scalar(XKind.Signed, 8), U64 = Scalar(XKind.Unsigned, 8),
            F32 = Scalar(XKind.Floating, 4), F64 = Scalar(XKind.Floating, 8),
            Bool = Scalar(XKind.Boolean, 1), Char = Scalar(XKind.Character, 1),
            String = Make(new XDescription { kind = XKind.String, size = (uint)sizeof(XHead), align = 4 });

        static XTypeRef Scalar(XKind kind, int size) =>
            Make(new XDescription { kind = kind, size = (uint)size, align = (uint)size });

        static XTypeRef Make(XDescription d, byte* start = null, bool optional = false) {
            d.start = start;
            return new XTypeRef(Native.xc_type(&d), start, (int)d.size, (int)d.align, optional);
        }

        // Of the enums with these numbers.
        public static XTypeRef Enum<N>() where N : unmanaged =>
            Scalar(IsSigned(typeof(N)) ? XKind.SignedEnum : XKind.UnsignedEnum, sizeof(N));

        // Bytes that are kept for later versions.
        public static XTypeRef Spare(int size) => Make(new XDescription { kind = XKind.Spare, size = (uint)size, align = 1 });

        public static XTypeRef Vector(XTypeRef element) =>
            Make(new XDescription { kind = XKind.Vector, size = (uint)sizeof(XHead), align = 4, element = element.P });
        public static XTypeRef Map(XTypeRef key, XTypeRef value) =>
            Make(new XDescription { kind = XKind.Map, size = (uint)sizeof(XHead), align = 4, element = key.P, value = value.P });

        // The value, one byte that says whether there is one, and zeros up to a multiple of its alignment.
        public static XTypeRef Optional(XTypeRef value) {
            var d = new XDescription { kind = XKind.Optional, align = (uint)value.Align, element = value.P };
            d.size = (uint)Up(value.Size + 1, value.Align);
            return Make(d, null, true);
        }
        public static XTypeRef Array(XTypeRef element, int count) {
            byte* start = null;
            if (element.Start != null) {
                start = Alloc(count * element.Size);
                for (int i = 0; i < count; ++i)
                    Bytes(element.Start, element.Size).CopyTo(Bytes(start + i * element.Size, element.Size));
            }
            var d = new XDescription { kind = XKind.Array, align = (uint)element.Align, element = element.P };
            d.size = (uint)(count * element.Size);
            d.count = (uint)count;
            return Make(d, start, element.Optional);
        }

        // All fields in the order of their offsets. `start`: the bytes of T{} in C++ that are not 0. `before`: the version of
        // this record that came before, or default.
        public static XTypeRef Record(int size, int align, (int offset, byte value)[] start, XTypeRef before,
                                      params (string name, int offset, XTypeRef type)[] fields) {
            var list = (XField*)Alloc(fields.Length * sizeof(XField));
            bool optional = false;
            for (int i = 0; i < fields.Length; ++i) {
                var (name, offset, type) = fields[i];
                list[i].name = Copy(Encoding.ASCII.GetBytes(name));
                list[i].nameLength = (uint)name.Length;
                list[i].offset = (uint)offset;
                list[i].type = type.P;
                optional |= type.Optional;
            }
            var d = new XDescription { kind = XKind.Record, size = (uint)size, align = (uint)align, before = before.P };
            d.count = (uint)fields.Length;
            d.fields = list;
            if (start == null) return Make(d, null, optional);
            byte* bytes = Alloc(size);
            foreach (var (offset, value) in start) bytes[offset] = value;
            return Make(d, bytes, optional);
        }

        // The same for a C# value, whose layout must be the one that C++ has.
        public static XTypeRef Value<T>(XTypeRef type) where T : unmanaged {
            if (sizeof(T) != type.Size || AlignOf<T>() != type.Align)
                throw new XBufferException("XBuffer: " + typeof(T) + " has " + sizeof(T) + " bytes here and " + type.Size +
                                           " in C++; generate the C# code again from the current C++ types");
            return type;
        }

        // Sequential layout puts `value` where C++ would.
        struct Aligned<T> where T : unmanaged {
            public byte before;
            public T value;
        }
        static int AlignOf<T>() where T : unmanaged {
            Aligned<T> a;
            return (int)((byte*)&a.value - (byte*)&a);
        }

        // The type of a C# value.
        internal static XTypeRef Find<T>() where T : unmanaged {
            if (typeof(T) == typeof(XBool)) return Bool;
            if (typeof(T).IsEnum) return Enum<T>();
            if (default(T) is IXValue value) return value.Type;
            return Number(typeof(T));
        }
        static XTypeRef Number(Type t) =>
            t == typeof(sbyte) ? I8 : t == typeof(byte) ? U8 : t == typeof(short) ? I16 : t == typeof(ushort) ? U16 :
            t == typeof(int) ? I32 : t == typeof(uint) ? U32 : t == typeof(long) ? I64 : t == typeof(ulong) ? U64 :
            t == typeof(float) ? F32 : t == typeof(double) ? F64 :
            throw new XBufferException("XBuffer: " + t + " is no type of a message; use those that the generated code uses");
        internal static bool IsSigned(Type t) {
            if (t.IsEnum) t = t.GetEnumUnderlyingType();
            return t == typeof(sbyte) || t == typeof(short) || t == typeof(int) || t == typeof(long);
        }

        // The value that C++ gives a new T.
        public static T Default<T>() where T : unmanaged => XType<T>.Start == null ? default : *(T*)XType<T>.Start;

        // A copy of a C# struct can have anything in its padding, and an XOptional must not.
        [MethodImpl(Inline)]
        public static void Put<T>(byte* place, T value) where T : unmanaged {
            *(T*)place = value;
            if (XType<T>.Optional) Clean<T>(place, 1);
        }
        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static void Clean<T>(byte* place, int count) where T : unmanaged =>
            Native.xc_clean(XType<T>.Ref.P, place, (uint)count);

        [MethodImpl(Inline)]
        public static void CheckIndex(int index, int length) {
            if ((uint)index >= (uint)length) XThrow.Index();
        }

        internal static int Up(int offset, int align) => (offset + align - 1) & -align;
        static Span<byte> Bytes(byte* p, int size) => new Span<byte>(p, size);
        static byte* Alloc(int bytes) {
            var p = (byte*)Marshal.AllocHGlobal(Math.Max(bytes, 1));
            Bytes(p, bytes).Clear();
            return p;
        }
        static byte* Copy(byte[] bytes) {
            byte* p = Alloc(bytes.Length);
            bytes.CopyTo(Bytes(p, bytes.Length));
            return p;
        }
    }

    internal static unsafe class XType<T> where T : unmanaged {
        internal static readonly XTypeRef Ref = XT.Find<T>();
        internal static readonly byte* Start = Ref.Start;
        internal static readonly bool Optional = Ref.Optional;
    }

    // A message as the native core knows it. Throws if the C# code and the C++ types are not of the same version.
    internal static unsafe class XMessage<R> where R : struct, IXView<R>, IXMessage {
        internal static readonly void* P = Make();
        static void* Make() {
            Native.CheckVersion();
            byte[] name = Encoding.ASCII.GetBytes(default(R).Name);
            ulong fingerprint;
            void* message;
            fixed (byte* n = name)
                message = Native.xc_message(n, (uint)name.Length, default(R).Type.P, default(R).ToPlayers ? 1u : 0u, &fingerprint);
            if (fingerprint != default(R).Fingerprint)
                throw new XBufferException("XBuffer: the generated code of " + typeof(R) +
                                           " does not describe its C++ type; generate it again");
            return message;
        }
    }
}
