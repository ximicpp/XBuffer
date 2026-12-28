using System;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // The entries of a map in the order of their keys, which is that of C++: numbers and enums by value, strings by bytes. They
    // lie in this order themselves; or, in a map whose values have containers, signposts in front of the block do: each has the
    // key, or its first 8 bytes, and at its end the distance from the first entry to its own. docs/rewrite/API.md, "Maps".
    internal readonly unsafe struct XSorted {
        readonly byte* data;        // the first entry in the block
        readonly byte* first;       // where the first key is found
        readonly long stride;       // from there to the next one
        readonly int size, sign;    // sign: the size of a signpost, 0 without them

        [MethodImpl(XT.Inline)]
        internal XSorted(byte* head, int entry, int signpost) {
            size = (int)((XHead*)head)->size;
            data = first = XHead.Data(head);
            stride = entry;
            sign = 0;
            if (signpost != 0 && ((uint)((XHead*)head)->word & 3) == XHead.Roomy && (XHead.Front(data) & 1) != 0) {
                sign = signpost;
                stride = -signpost;
                first = data - 8 - signpost;
            }
        }

        [MethodImpl(XT.Inline)]
        internal byte* Entry(int index) {
            byte* at = first + index * stride;
            return sign == 0 ? at : data + *(uint*)(at + sign - 4);
        }

        // The index of the entry with this key, or where it belongs.
        [MethodImpl(XT.Inline)]
        internal int Find<K>(K key, out bool found) where K : unmanaged {
            int index = 0;
            found = false;
            if (size == 0) return 0;
            for (int count = size; count > 1;) {
                int half = count >> 1, middle = index + half;
                if (!Below(key, *(K*)(first + middle * stride))) index = middle;
                count -= half;
            }
            K last = *(K*)(first + index * stride);
            if (Below(last, key)) return index + 1;
            found = !Below(key, last);
            return index;
        }

        [MethodImpl(XT.Inline)]
        static bool Below<K>(K a, K b) where K : unmanaged {
            if (XKey<K>.Signed) {
                return sizeof(K) == 1 ? *(sbyte*)&a < *(sbyte*)&b : sizeof(K) == 2 ? *(short*)&a < *(short*)&b :
                       sizeof(K) == 4 ? *(int*)&a < *(int*)&b : *(long*)&a < *(long*)&b;
            }
            return sizeof(K) == 1 ? *(byte*)&a < *(byte*)&b : sizeof(K) == 2 ? *(ushort*)&a < *(ushort*)&b :
                   sizeof(K) == 4 ? *(uint*)&a < *(uint*)&b : *(ulong*)&a < *(ulong*)&b;
        }

        internal int Find(ReadOnlySpan<byte> key, out bool found) {
            ulong start = Start(key);
            int low = 0, high = size;
            while (low < high) {
                int middle = (low + high) / 2;
                byte* at = first + middle * stride;
                // The first 8 bytes decide most comparisons. Behind the end of a string there are zeros.
                ulong there = Highest(sign != 0 ? *(ulong*)at : FirstBytes(at));
                int order = there != start ? (there < start ? -1 : 1) : XHead.Text(Entry(middle)).SequenceCompareTo(key);
                if (order == 0) {
                    found = true;
                    return middle;
                }
                if (order < 0) low = middle + 1;
                else high = middle;
            }
            found = false;
            return low;
        }
        // In its head there are zeros behind a string. In a block, where another program may have put a short one too, anything
        // can follow its final zero.
        [MethodImpl(XT.Inline)]
        static ulong FirstBytes(byte* head) {
            if (((uint)((XHead*)head)->word & 3) == XHead.Short) return *(ulong*)(head + 1);
            ulong first = *(ulong*)XHead.Data(head);
            uint size = ((XHead*)head)->size;
            return size >= 8 ? first : first & ((1ul << (int)(8 * size)) - 1);
        }
        static ulong Start(ReadOnlySpan<byte> key) {
            ulong start = 0;
            var bytes = new Span<byte>(&start, 8);
            key.Slice(0, Math.Min(key.Length, 8)).CopyTo(bytes);
            return Highest(start);
        }
        static ulong Highest(ulong firstByteLowest) => System.Buffers.Binary.BinaryPrimitives.ReverseEndianness(firstByteLowest);
    }

    // A key type of C#: an integer or an enum.
    internal static class XKey<K> where K : unmanaged {
        internal static readonly bool Signed = XT.IsSigned(typeof(K));
    }

    // A type of map, with what C# has to know of its entries.
    internal readonly unsafe struct XMapType {
        internal readonly XTypeRef Type;
        internal readonly int Signpost;
        // Throws if the entries lie in another way than C# has them.
        internal XMapType(XTypeRef key, XTypeRef value, int entry, int valueAt) {
            Type = XT.Map(key, value);
            XEntry e;
            Native.xc_entry(Type.P, &e);
            if (e.size != entry || e.value != valueAt)
                throw new XBufferException("XBuffer: an entry of a map has another layout than in C++");
            Signpost = (int)e.signpost;
        }
        internal static XMapType Of<K>(XTypeRef value, int entry, int valueAt) where K : unmanaged {
            var kind = typeof(K).IsEnum ? typeof(K).GetEnumUnderlyingType() : typeof(K);
            if (kind == typeof(float) || kind == typeof(double) || typeof(IXValue).IsAssignableFrom(kind) || kind == typeof(XBool))
                throw new XBufferException("XBuffer: " + typeof(K) + " cannot be a key; keys are integers, enums and strings");
            return new XMapType(XType<K>.Ref, value, entry, valueAt);
        }
    }

    // What the maps with string keys do with a C# string, and both kinds in the same way.
    internal static unsafe class XMaps {
        [MethodImpl(XT.Inline)]
        internal static byte* Insert<K>(XCtl* c, in XMapType type, byte* head, int index, K key) where K : unmanaged =>
            Native.xc_insert_entry(c, type.Type.P, head, (uint)index, &key, (uint)sizeof(K));
        internal static byte* Insert(XCtl* c, in XMapType type, byte* head, int index, ReadOnlySpan<byte> key) {
            fixed (byte* k = key) return Native.xc_insert_entry(c, type.Type.P, head, (uint)index, k, (uint)key.Length);
        }
        internal static bool Remove(XCtl* c, in XMapType type, byte* head, int index, bool found) {
            if (found) Native.xc_erase_entry(c, type.Type.P, head, (uint)index);
            return found;
        }
        [MethodImpl(XT.Inline)]
        internal static int Checked(byte* head, int index) {
            if ((uint)index >= ((XHead*)head)->size) XThrow.Index();
            return index;
        }
    }
}
