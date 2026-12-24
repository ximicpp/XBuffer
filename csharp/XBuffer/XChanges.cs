using System;
using System.ComponentModel;
using System.Runtime.CompilerServices;

namespace XBufferNet {
    // A list, set or map: a container whose elements have positions.
    [EditorBrowsable(EditorBrowsableState.Never)]
    public interface IXList { }

    // The positions that XBuffer.Changed found, in ascending order, for one
    // foreach. No garbage.
    public readonly unsafe struct XChanges {
        readonly XCtl* c;
        readonly uint first, stride, count;     // the elements: offset, size, number
        internal XChanges(XCtl* c, uint first, int stride, uint count) {
            this.c = c;
            this.first = first;
            this.stride = (uint)stride;
            this.count = count;
        }
        public Enumerator GetEnumerator() => new Enumerator(this);

        public struct Enumerator {
            readonly XChanges all;
            uint at, end;       // of a run of changed elements
            internal Enumerator(XChanges all) {
                this.all = all;
                at = uint.MaxValue;
                end = 0;
            }
            public int Current { [MethodImpl(XT.Inline)] get => (int)at; }
            [MethodImpl(XT.Inline)]
            public bool MoveNext() => ++at < end || Next();
            [MethodImpl(MethodImplOptions.NoInlining)]
            bool Next() {
                uint past;
                at = Native.xc_changed(all.c, all.first, all.stride, all.count, at, &past);
                end = past;
                return at < all.count;
            }
        }
    }

    internal static unsafe class XPlace {
        // The offset, as it is now, of a view or an array in the buffer of
        // `c`. All of them start with {control block, offset, version}.
        internal static uint In<V>(XCtl* c, V view) where V : unmanaged {
            var at = (byte*)&view;
            var of = *(XCtl**)at;
            var place = (uint*)(at + sizeof(XCtl*));
            uint now = XCtl.Offset(of, place[0], place[1]);
            if (of != c) throw new ArgumentException("XBuffer: this view is not one of this buffer");
            return now;
        }
    }
}
