using System;
using System.Buffers;
using System.Collections.Generic;
using MemoryPack;

[MemoryPackable]
public partial class PackedUnit {
    public uint id, owner;
    public int x, y, hp;
    public string name;
}

[MemoryPackable]
public partial class PackedWorld {
    public ulong tick;
    public List<PackedUnit> units;

    // Into the objects of the message before: the fastest way MemoryPack has.
    public static void Read(ReadOnlySpan<byte> wire, ref PackedWorld world) => MemoryPackSerializer.Deserialize(wire, ref world);
    public static byte[] Write(PackedWorld world) => MemoryPackSerializer.Serialize(world);
    public static void Write(PackedWorld world, IBufferWriter<byte> output) => MemoryPackSerializer.Serialize(output, world);
}
