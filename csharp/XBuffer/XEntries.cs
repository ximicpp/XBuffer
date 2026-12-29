using System;
using System.Buffers.Binary;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // A type of map, with what C# has to know of its values.
    internal readonly unsafe struct XMapType {
        internal readonly void* P;
        internal readonly XTypeRef Type;
        internal readonly bool Stays;       // a value does not move when keys come and go
        internal XMapType(XTypeRef key, XTypeRef value, int valueSize) {
            Type = XT.Map(key, value);
            P = Type.P;
            XShape shape;
            Native.xc_shape(P, &shape);
            if (shape.key != key.Size || shape.value != valueSize)
                throw new XBufferException("XBuffer: the entries of a map lie in another way than in C++");
            Stays = shape.stays != 0;
        }
    }

    // A key type that is not a string.
    internal static class XKey<K> where K : unmanaged {
        internal static readonly bool Signed = XT.IsSigned(typeof(K)), Record = !typeof(K).IsPrimitive && !typeof(K).IsEnum;
    }

    // The block of a map: its keys in their order, which is that of C++: numbers and enums by value, strings by bytes, records field
    // by field. Then the values, in the order of the keys or, if there is `places`, where that says. docs/FORMAT.md
    internal readonly unsafe struct XEntries {
        readonly XCtl* c;
        readonly byte* keys, values;
        readonly uint* places;
        internal readonly uint Size;

        [MethodImpl(XT.Inline)]
        internal XEntries(XCtl* c, byte* handle, int key, bool stays) {
            this.c = c;
            uint at = ((XHandle*)handle)->at, capacity = Size = ((XHandle*)handle)->size;
            keys = XCtl.Content(c, at);
            uint free = 0;
            if ((at & 1) == 0) {
                capacity = ((uint*)keys)[-2];
                free = ((uint*)keys)[-1];
            }
            byte* next = keys + Up8((nuint)capacity * (uint)key);
            places = null;
            if (stays && (at & 1) == 0) {
                if (free != 0) places = (uint*)next;
                next += Up8((nuint)capacity * 4);
            }
            values = next;
        }
        [MethodImpl(XT.Inline)]
        static nuint Up8(nuint bytes) => (bytes + 7) & ~(nuint)7;

        [MethodImpl(XT.Inline)]
        internal byte* Key(int index, int stride) => keys + (nint)index * stride;
        [MethodImpl(XT.Inline)]
        internal byte* Value(int index, int stride) => values + (places != null ? places[index] : (nint)index * stride);

        // The index of a key, or where it belongs. A record is looked for by the library.
        [MethodImpl(XT.Inline)]
        internal int Find<K>(K key, out bool found) where K : unmanaged {
            found = false;
            if (Size == 0) return 0;
            K* at = (K*)keys;
            for (uint count = Size; count > 1;) {
                uint half = count >> 1;
                K* middle = at + half;
                at = Below(key, *middle) ? at : middle;
                count -= half;
            }
            int index = (int)(at - (K*)keys);
            if (Below(*at, key)) return index + 1;
            found = !Below(key, *at);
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
            int low = 0, high = (int)Size;
            while (low < high) {
                int middle = (low + high) >> 1;
                byte* handle = keys + (nint)middle * sizeof(XHandle);
                // The first 8 bytes decide most comparisons. A key lies in its handle or in an exact block of at least 8 bytes, and
                // zeros are behind it.
                bool inBlock = (((XHandle*)handle)->at & 1) != 0;
                ulong there = Highest(inBlock ? *(ulong*)XCtl.Content(c, ((XHandle*)handle)->at) : *(ulong*)handle >> 8);
                int order = there != start ? (there < start ? -1 : 1) : XCtl.Text(c, handle).SequenceCompareTo(key);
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
        static ulong Start(ReadOnlySpan<byte> key) {
            ulong start = 0;
            key.Slice(0, Math.Min(key.Length, 8)).CopyTo(new Span<byte>(&start, 8));
            return Highest(start);
        }
        [MethodImpl(XT.Inline)]
        static ulong Highest(ulong firstByteLowest) => BinaryPrimitives.ReverseEndianness(firstByteLowest);
    }

    // What the four maps do in the same way. `p` is the handle of the map, and the view is known to be valid.
    internal static unsafe class XMaps {
        // The value of this key, or null.
        [MethodImpl(XT.Inline)]
        internal static byte* Find<K>(XCtl* c, in XMapType type, byte* p, K key, int stride, out int index)
            where K : unmanaged {
            if (XKey<K>.Record) {
                uint at;
                byte* value = Native.xc_find(c, type.P, p, &key, (uint)sizeof(K), &at);
                index = (int)at;
                return value;
            }
            var entries = new XEntries(c, p, sizeof(K), type.Stays);
            index = entries.Find(key, out bool found);
            return found ? entries.Value(index, stride) : null;
        }
        internal static byte* Find(XCtl* c, in XMapType type, byte* p, ReadOnlySpan<byte> key, int stride, out int index) {
            var entries = new XEntries(c, p, sizeof(XHandle), type.Stays);
            index = entries.Find(key, out bool found);
            return found ? entries.Value(index, stride) : null;
        }

        internal static byte* GetOrAdd<K>(XCtl* c, in XMapType type, byte* p, K key, int stride) where K : unmanaged {
            byte* value = Find(c, type, p, key, stride, out int index);
            return value != null ? value : Native.xc_insert_entry(c, type.P, p, (uint)index, &key, (uint)sizeof(K));
        }
        internal static byte* GetOrAdd(XCtl* c, in XMapType type, byte* p, ReadOnlySpan<byte> key, int stride) {
            byte* value = Find(c, type, p, key, stride, out int index);
            if (value != null) return value;
            fixed (byte* k = key) return Native.xc_insert_entry(c, type.P, p, (uint)index, k, (uint)key.Length);
        }

        internal static bool Remove<K>(XCtl* c, in XMapType type, byte* p, K key, int stride) where K : unmanaged {
            if (Find(c, type, p, key, stride, out int index) == null) return false;
            Native.xc_erase_entry(c, type.P, p, (uint)index);
            return true;
        }
        internal static bool Remove(XCtl* c, in XMapType type, byte* p, ReadOnlySpan<byte> key, int stride) {
            if (Find(c, type, p, key, stride, out int index) == null) return false;
            Native.xc_erase_entry(c, type.P, p, (uint)index);
            return true;
        }
        internal static void RemoveAt(XCtl* c, in XMapType type, byte* p, int index) {
            if ((uint)index >= ((XHandle*)p)->size) XThrow.Index();
            Native.xc_erase_entry(c, type.P, p, (uint)index);
        }

        // To read the entry at this index.
        [MethodImpl(XT.Inline)]
        internal static XEntries Entries(XCtl* c, in XMapType type, byte* p, int index, int key) {
            var entries = new XEntries(c, p, key, type.Stays);
            if ((uint)index >= entries.Size) XThrow.Index();
            return entries;
        }
    }
}
