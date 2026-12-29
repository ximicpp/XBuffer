using System;
using System.Buffers;
using System.Collections.Generic;
using System.Diagnostics;
using System.Threading;
using Game;
using XBufferNet;

// The time and the garbage of what a client does with a WorldView: receive it, read it, change it, send it or its changes on.
// MemoryPack does the same with the same units. Arguments pick the cells with one of them in their names.
internal static class Bench {
    const int Rounds = 12;
    static long sink;       // what was read, so that the reading stays
    static Action<string> print;
    static string[] only = { "" };

    static void Main(string[] arguments) {
        XChecks.Enabled = false;
        if (arguments.Length != 0) only = arguments;
        // The first passes let the runtime finish compiling, which it does in the background and in several steps.
        print = _ => { };
        for (int pass = 0; pass < 3; ++pass) {
            Units(20, 60);
            Units(1000, 60);
            Thread.Sleep(200);
        }
        print = Console.WriteLine;
        Units(20, 200);
        Units(1000, 200);
    }

    // The best of some rounds, in nanoseconds for one of the `each` things `work` does.
    static double Time(string what, int milliseconds, Action work, int each = 1) {
        if (!Array.Exists(only, part => what.Contains(part))) return double.NaN;
        var watch = Stopwatch.StartNew();
        int count = 0;
        do {
            work();
            ++count;
        } while (watch.ElapsedMilliseconds < milliseconds / 4);
        count = Math.Max(1, count * 3 / Rounds);
        double best = double.MaxValue;
        long garbage = GC.GetAllocatedBytesForCurrentThread();
        for (int round = 0; round < Rounds; ++round) {
            long start = Stopwatch.GetTimestamp();
            for (int i = 0; i < count; ++i) work();
            best = Math.Min(best, (Stopwatch.GetTimestamp() - start) * 1e9 / Stopwatch.Frequency / count / each);
        }
        garbage = (GC.GetAllocatedBytesForCurrentThread() - garbage) / Rounds / count / each;
        print(string.Format("  {0,-50}{1,10:F1} ns{2,8} B", what, best, garbage));
        return best;
    }

    static string NameOf(int i) => i % 2 != 0 ? "Archer Captain " + i : "u" + i;
    static readonly byte[] Renamed = System.Text.Encoding.UTF8.GetBytes("Renamed Commander of the North");

    static void Fill(WorldView world, PackedWorld all, byte[][] names) {
        world.tick = all.tick;
        var units = world.units;
        units.Clear();
        units.Reserve(all.units.Count);
        for (int i = 0; i < all.units.Count; ++i) {
            var from = all.units[i];
            var unit = units.Add();
            unit.id = from.id;
            unit.owner = from.owner;
            unit.x = from.x;
            unit.y = from.y;
            unit.hp = from.hp;
            unit.name.Set(names[i]);
        }
    }

    static void Units(int units, int milliseconds) {
        var packed = new PackedWorld { tick = 7, units = new List<PackedUnit>() };
        var names = new byte[units][];
        for (int i = 0; i < units; ++i) {
            packed.units.Add(new PackedUnit { id = (uint)i + 1, owner = (uint)i % 50, x = i * 3, y = i * 5, hp = 100 + i % 100, name = NameOf(i) });
            names[i] = System.Text.Encoding.UTF8.GetBytes(NameOf(i));
        }
        int one = units / 2;
        using var source = new XBuffer<WorldView>();
        Fill(source.Root, packed, names);
        var wire = source.Pack().ToArray();
        print(units + " units, " + wire.Length + " bytes");

        // ---- receiving and reading
        var fromServer = new XReceiver(XLink.Trusted, 1 << 26);
        var fromClient = new XReceiver(XLink.Untrusted, 1 << 26);
        using var buffer = new XBuffer<WorldView>();
        double read = Time("receive, read all", milliseconds, () => {
            Require(fromServer.Load(buffer, wire));
            ReadAll(buffer.Root);
        });
        Time("receive with the full check, read all", milliseconds, () => {
            Require(fromClient.Load(buffer, wire));
            ReadAll(buffer.Root);
        });
        Time("receive, read one field", milliseconds, () => {
            Require(fromServer.Load(buffer, wire));
            sink = buffer.Root.units[one].hp;
        });

        // ---- changing and sending
        Time("receive, change one hp, send", milliseconds, () => {
            Require(fromServer.Load(buffer, wire));
            buffer.Root.units[one].hp -= 3;
            sink = buffer.Borrow().Length;
        });
        Time("receive, rename every tenth, send", milliseconds, () => {
            Require(fromServer.Load(buffer, wire));
            var all = buffer.Root.units;
            for (int i = 0; i < all.Count; i += 10) all[i].name.Set(Renamed);
            sink = buffer.Borrow().Length;
        });
        Time("fill, send", milliseconds, () => {
            Fill(source.Root, packed, names);
            sink = source.Borrow().Length;
        });
        Time("pack", milliseconds, () => sink = source.Pack().Length);
        Time("remove a unit, add one with a long name", milliseconds, () => {
            var all = buffer.Root.units;
            for (int i = 0; i < 100; ++i) {
                all.RemoveAt(all.Count - 1);
                var unit = all.Add();
                unit.id = 5;
                unit.name.Set(Renamed);
            }
            buffer.Tidy();
        }, 100);

        // ---- transactions and deltas
        using var sender = new XDeltaSender<WorldView>();
        using var follower = new XBuffer<WorldView>();
        var receiver = new XDeltaReceiver<WorldView>();
        Require(fromServer.Load(source, wire));     // without the room that filling it has left
        Require(receiver.Apply(follower, sender.Next(source).Bytes, 1 << 26));
        int turn = 0;
        Time("change one hp, make and apply the delta", milliseconds, () => {
            var all = source.Root.units;
            all[(turn += 7) % all.Count].hp ^= 1;
            Require(receiver.Apply(follower, sender.Next(source).Bytes, 1 << 26));
        });
        Time("the same with a transaction of the sender", milliseconds, () => {
            sender.Transact(source, turn += 7, static (world, turn) => {
                var all = world.units;
                all[turn % all.Count].hp ^= 1;
                return true;
            });
            Require(receiver.Apply(follower, sender.Next(source).Bytes, 1 << 26));
        });
        Time("change 3% of the units, make and apply the delta", milliseconds, () => {
            var all = source.Root.units;
            for (int i = 0; i < all.Count; i += 33) {
                var unit = all[i];
                unit.x ^= 1;
                unit.hp ^= 1;
            }
            Require(receiver.Apply(follower, sender.Next(source).Bytes, 1 << 26));
        });
        Time("change one hp in a transaction", milliseconds, () => {
            source.Transact(turn += 7, static (world, turn) => {
                var all = world.units;
                all[turn % all.Count].hp ^= 1;
                return true;
            });
        });

        // ---- one list, one map
        using var kitchen = new XBuffer<Kitchen>();
        Time("add an int", milliseconds, () => {
            var scores = kitchen.Root.scores;
            scores.Clear();
            for (int i = 0; i < 1000; ++i) scores.Add(i);
            sink = kitchen.Borrow().Length;
        }, 1000);
        for (uint i = 0; i < 1000; ++i) kitchen.Root.quests.Set(i * 3, (int)i);
        Time("find a key in a map of 1000", milliseconds, () => {
            var quests = kitchen.Root.quests;
            for (uint i = 0; i < 1000; ++i) sink = quests[i * 7 % 1000 * 3];
        }, 1000);

        // ---- MemoryPack
        var packedWire = PackedWorld.Write(packed);
        var output = new ArrayBufferWriter<byte>(1 << 17);
        PackedWorld kept = null;
        double other = Time("MemoryPack: receive, read all", milliseconds, () => {
            PackedWorld.Read(packedWire, ref kept);
            long sum = 0;
            foreach (var u in kept.units) sum += u.id + u.owner + u.x + u.y + u.hp + u.name.Length + u.name[0];
            sink = sum;
        });
        Time("MemoryPack: receive, change one hp, send", milliseconds, () => {
            PackedWorld.Read(packedWire, ref kept);
            kept.units[one].hp -= 3;
            output.Clear();
            PackedWorld.Write(kept, output);
        });
        print(string.Format("  receive, read all: {0:F1} times as fast as MemoryPack", other / read));
    }

    static void ReadAll(WorldView world) {
        long sum = 0;
        foreach (Unit u in world.units) {
            var name = u.name.Utf8;
            sum += u.id + u.owner + u.x + u.y + u.hp + name.Length + name[0];
        }
        sink = sum;
    }

    static void Require(XError error) {
        if (error != XError.Ok) throw new XBufferException(error);
    }
}
