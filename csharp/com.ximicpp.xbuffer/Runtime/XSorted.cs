using System;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // The binary search of sets and maps. The order is C++'s: numbers and
    // enums by value, strings by bytes.
    internal static unsafe class XSorted {
        interface ILess<K> { bool Less(K a, K b); }
        struct I8 : ILess<sbyte> { [MethodImpl(XT.Inline)] public bool Less(sbyte a, sbyte b) => a < b; }
        struct U8 : ILess<byte> { [MethodImpl(XT.Inline)] public bool Less(byte a, byte b) => a < b; }
        struct I16 : ILess<short> { [MethodImpl(XT.Inline)] public bool Less(short a, short b) => a < b; }
        struct U16 : ILess<ushort> { [MethodImpl(XT.Inline)] public bool Less(ushort a, ushort b) => a < b; }
        struct I32 : ILess<int> { [MethodImpl(XT.Inline)] public bool Less(int a, int b) => a < b; }
        struct U32 : ILess<uint> { [MethodImpl(XT.Inline)] public bool Less(uint a, uint b) => a < b; }
        struct I64 : ILess<long> { [MethodImpl(XT.Inline)] public bool Less(long a, long b) => a < b; }
        struct U64 : ILess<ulong> { [MethodImpl(XT.Inline)] public bool Less(ulong a, ulong b) => a < b; }
        struct F32 : ILess<float> { [MethodImpl(XT.Inline)] public bool Less(float a, float b) => a < b; }
        struct F64 : ILess<double> { [MethodImpl(XT.Inline)] public bool Less(double a, double b) => a < b; }

        // The index of the first element whose key is not below `key`, and
        // whether it has that key. The keys start the elements, which are
        // `stride` bytes apart.
        internal static uint Find<K>(XHead* head, int stride, K key, out bool found) where K : unmanaged {
            switch (XKey<K>.Order) {
                case XScalar.I8: return Find<sbyte, I8>(head, stride, *(sbyte*)&key, out found);
                case XScalar.U8: return Find<byte, U8>(head, stride, *(byte*)&key, out found);
                case XScalar.I16: return Find<short, I16>(head, stride, *(short*)&key, out found);
                case XScalar.U16: return Find<ushort, U16>(head, stride, *(ushort*)&key, out found);
                case XScalar.I32: return Find<int, I32>(head, stride, *(int*)&key, out found);
                case XScalar.U32: return Find<uint, U32>(head, stride, *(uint*)&key, out found);
                case XScalar.I64: return Find<long, I64>(head, stride, *(long*)&key, out found);
                case XScalar.U64: return Find<ulong, U64>(head, stride, *(ulong*)&key, out found);
                case XScalar.F32:
                    if (!float.IsNaN(*(float*)&key)) return Find<float, F32>(head, stride, *(float*)&key, out found);
                    break;
                default:
                    if (!double.IsNaN(*(double*)&key)) return Find<double, F64>(head, stride, *(double*)&key, out found);
                    break;
            }
            found = false;
            return NaN;
        }
        const uint NaN = uint.MaxValue;     // no place in the order

        static uint Find<K, L>(XHead* head, int stride, K key, out bool found) where K : unmanaged where L : struct, ILess<K> {
            byte* data = (byte*)head + head->delta;
            uint low = 0, high = head->size;
            while (low < high) {
                uint mid = (low + high) / 2;
                if (default(L).Less(*(K*)(data + (long)mid * stride), key)) low = mid + 1;
                else high = mid;
            }
            found = low < head->size && !default(L).Less(key, *(K*)(data + (long)low * stride));
            return low;
        }

        internal static uint Find(XHead* head, int stride, ReadOnlySpan<byte> key, out bool found) {
            byte* data = (byte*)head + head->delta;
            uint low = 0, high = head->size;
            while (low < high) {
                uint mid = (low + high) / 2;
                int order = XCtl.Text(data + (long)mid * stride).SequenceCompareTo(key);
                if (order == 0) {
                    found = true;
                    return mid;
                }
                if (order < 0) low = mid + 1;
                else high = mid;
            }
            found = false;
            return low;
        }

        // The offset of the element with this key; made, with the rest of it
        // zero, when there is none.
        internal static uint Make<K>(XCtl* c, XType* element, uint head, int stride, K key, out bool made) where K : unmanaged {
            var h = (XHead*)(c->image + head);
            uint i = Find(h, stride, key, out bool found);
            made = !found;
            if (found) return head + (uint)(h->delta + (int)i * stride);
            if (i == NaN) XThrow.NaN();
            uint at = XCtl.Open(c, element, head, i);
            *(K*)(c->image + at) = key;
            return at;
        }
        internal static uint Make(XCtl* c, XType* element, uint head, int stride, ReadOnlySpan<byte> key, out bool made) {
            var h = (XHead*)(c->image + head);
            uint i = Find(h, stride, key, out bool found);
            made = !found;
            return found ? head + (uint)(h->delta + (int)i * stride) : XCtl.OpenText(c, element, head, i, key);
        }

        // Not on the first element of a zeroed head, whose data has no place.
        [MethodImpl(XT.Inline)]
        internal static uint Element(XCtl* c, uint head, int stride, int index) {
            var h = (XHead*)(c->image + head);
            if ((uint)index >= h->size) XThrow.Index();
            return head + (uint)(h->delta + index * stride);
        }

        internal static int Up(int offset, int align) => (offset + align - 1) & -align;
    }

    // A key type of C#: a number or an enum.
    internal static unsafe class XKey<K> where K : unmanaged {
        internal static readonly XTypeRef Type = Choose();
        internal static readonly XScalar Order = Type.P->order;
        static XTypeRef Choose() {
            var t = typeof(K).IsEnum ? Enum.GetUnderlyingType(typeof(K)) : typeof(K);
            return t == typeof(sbyte) ? XT.I8 : t == typeof(byte) ? XT.U8 :
                   t == typeof(short) ? XT.I16 : t == typeof(ushort) ? XT.U16 :
                   t == typeof(int) ? XT.I32 : t == typeof(uint) ? XT.U32 :
                   t == typeof(long) ? XT.I64 : t == typeof(ulong) ? XT.U64 :
                   t == typeof(float) ? XT.F32 : t == typeof(double) ? XT.F64 :
                   throw new XBufferException("XBuffer: " + typeof(K) + " cannot be a key; keys are numbers, enums and strings");
        }
    }
}
