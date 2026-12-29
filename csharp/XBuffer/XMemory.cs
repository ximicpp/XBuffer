using System;
using System.Buffers;

namespace XBufferNet {
    // The bytes of a message as Memory, for calls that take no Span. It throws once the buffer is sent again, received into or
    // disposed; like a Span it does not see a change of the content.
    internal sealed unsafe class XMemory : MemoryManager<byte> {
        XCtl* c;
        uint number;
        byte* start;
        int length;

        internal static Memory<byte> Of(ref XMemory memory, XCtl* c, ReadOnlySpan<byte> bytes) {
            memory ??= new XMemory();
            fixed (byte* b = bytes) memory.start = b;
            memory.c = c;
            memory.number = c->current;
            memory.length = bytes.Length;
            return memory.Memory;
        }

        public override Span<byte> GetSpan() {
            if (c->current != number)
                throw new InvalidOperationException("XBuffer: the buffer was sent, received into or disposed since this memory was taken");
            return new Span<byte>(start, length);
        }
        public override MemoryHandle Pin(int index = 0) {
            fixed (byte* place = GetSpan()) return new MemoryHandle(place + index);     // native memory: it does not move
        }
        public override void Unpin() { }
        protected override void Dispose(bool disposing) { }
    }
}
