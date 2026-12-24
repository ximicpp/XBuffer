using System;
using System.Buffers;
using System.Collections.Generic;
using System.Diagnostics;
using Game;
using XBufferNet;

// The time and the garbage of what a client does with a WorldView: receive it,
// read it, change it, send it on. MemoryPack does the same with the same units.
internal static class Bench {
    const int Rounds = 12;
    static long sink;       // what was read, so that the reading stays
    static Action<string> print;

    static void Main() {
        XChecks.Enabled = false;
        // The first pass lets the runtime finish compiling.
        print = _ => { };
        Units(20, 200);
        Units(1000, 200);
        print = Console.WriteLine;
        Units(20, 200);
        Units(1000, 200);
    }

    // The best of some rounds, in nanoseconds for one of the `each` things `work` does.
    static double Time(string what, int milliseconds, Action work, int each = 1) {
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
        print(string.Format("  {0,-46}{1,10:F1} ns{2,8} B", what, best, garbage));
        return best;
    }

    static string NameOf(int i) => i % 2 != 0 ? "Archer Captain " + i : "u" + i;

    static void Units(int units, int milliseconds) {
        var renamed = new byte[] { 82, 101, 110, 97, 109, 101, 100, 32, 67, 111, 109, 109, 97, 110, 100, 101, 114, 32, 111, 102,
                                   32, 116, 104, 101, 32, 78, 111, 114, 116, 104 };    // "Renamed Commander of the North"
        using var source = XBuffer<WorldView>.Create();
        var packed = new PackedWorld { tick = 7, units = new List<PackedUnit>() };
        source.Root.tick_(7);
        for (int i = 0; i < units; ++i) {
            var p = new PackedUnit { id = (uint)i + 1, owner = (uint)i % 50, x = i * 3, y = i * 5, hp = 100 + i % 100, name = NameOf(i) };
            packed.units.Add(p);
            var u = source.Root.units.Add();
            u.id = p.id;
            u.owner = p.owner;
            u.x = p.x;
            u.y = p.y;
            u.hp = p.hp;
            u.name.Set(p.name);
        }
        source.Relayout();
        var wire = source.Wire.ToArray();
        int middle = units / 2;
        print(units + " units, " + wire.Length + " bytes");

        using var server = new XBuffer<WorldView>(XLink.FromServer);
        using var client = new XBuffer<WorldView>(XLink.FromClient);
        void Receive(XBuffer<WorldView> buffer) => Require(buffer.Load(wire) == XError.Ok);
        double read = Time("receive, read all", milliseconds, () => {
            Receive(server);
            ReadAll(server.Root);
        });
        Time("receive with the full check, read all", milliseconds, () => {
            Receive(client);
            ReadAll(client.Root);
        });
        wire.CopyTo(server.Prepare(wire.Length));
        Time("receive in place, read all", milliseconds, () => {
            server.Prepare(wire.Length);    // the bytes are there from the round before
            Require(server.Commit(wire.Length) == XError.Ok);
            ReadAll(server.Root);
        });
        Time("receive, read one field", milliseconds, () => {
            Receive(server);
            sink = server.Root.units[middle].hp;
        });
        Time("receive, change one hp, send", milliseconds, () => {
            Receive(server);
            var unit = server.Root.units[middle];
            unit.hp -= 3;
            sink = server.Wire.Length;
        });
        Time("receive, rename every tenth, send", milliseconds, () => {
            Receive(server);
            var all = server.Root.units;
            for (int i = 0; i < units; i += 10) all[i].name.Set(renamed);
            sink = server.Wire.Length;
        });

        using var baseline = new XDeltaBaseline();
        using var replica = new XBuffer<WorldView>(XLink.FromServer);
        Require(replica.ApplyDelta(source.SaveDelta(baseline)) == XError.Ok);
        int turn = 0;
        Time("change one hp, make and apply the delta", milliseconds, () => {
            var unit = source.Root.units[(turn += 7) % units];
            unit.hp ^= 1;
            Require(replica.ApplyDelta(source.SaveDelta(baseline)) == XError.Ok);
        });

        // Which units to show again, of 3 in 100 that changed.
        using var tracking = new XBuffer<WorldView>(XLink.FromServer);
        using var second = new XDeltaBaseline();
        void Change(XBuffer<WorldView> receiver, XDeltaBaseline of) {
            var all = source.Root.units;
            for (int i = 0; i < units; i += 33) {
                var unit = all[i];
                unit.x ^= 1;
                unit.hp ^= 1;
            }
            Require(receiver.ApplyDelta(source.SaveDelta(of)) == XError.Ok);
        }
        Time("change 3% of the units, make and apply the delta", milliseconds, () => Change(replica, baseline));
        var shown = new Shown[units];
        Time("  the same, compare every unit with a copy", milliseconds, () => {
            Change(replica, baseline);
            var all = replica.Root.units;
            for (int i = 0; i < all.Count; ++i)
                if (shown[i].Update(all[i])) ++sink;
        });
        Change(tracking, second);
        tracking.ClearChanges();
        Time("  the same, ask Changed", milliseconds, () => {
            Change(tracking, second);
            foreach (int i in tracking.Changed(tracking.Root.units)) sink += i;
            tracking.ClearChanges();
        });

        using var kitchen = XBuffer<Kitchen>.Create();
        Time("add an int", milliseconds, () => {
            var scores = kitchen.Root.scores;
            scores.Clear();
            for (int i = 0; i < 1000; ++i) scores.Add(i);
        }, 1000);
        for (uint i = 0; i < 1000; ++i) kitchen.Root.quests.Set(i * 3, (int)i);
        Time("find a key in a map of 1000", milliseconds, () => {
            var quests = kitchen.Root.quests;
            for (uint i = 0; i < 1000; ++i) sink = quests[i * 7 % 1000 * 3];
        }, 1000);
        Time("remove a unit, add one with a long name", milliseconds, () => {
            var all = server.Root.units;
            for (int i = 0; i < 100; ++i) {
                all.RemoveAt(all.Count - 1);
                var unit = all.Add();
                unit.id = 5;
                unit.name.Set(renamed);
            }
        }, 100);

        for (int i = 0; i < units; ++i) kitchen.Root.heroes.Add().id = (uint)i;
        for (int i = 0; i < 10; ++i) kitchen.Root.lines.Add();
        Time("a step of a loop, an insertion elsewhere", milliseconds, () => {
            var root = kitchen.Root;
            foreach (Hero hero in root.heroes) {
                root.lines.Insert(0);
                root.lines.RemoveAt(10);
                sink = hero.id;
            }
        }, units);
        var held = kitchen.Root.heroes[0];
        for (int i = 0; i < 5000; ++i) {
            kitchen.Root.lines.Insert(0);
            kitchen.Root.lines.RemoveAt(10);
        }
        Time("read through a view 10,000 moves old", milliseconds, () => sink = held.id);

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
            kept.units[middle].hp -= 3;
            output.Clear();
            PackedWorld.Write(kept, output);
        });
        print(string.Format("  receive, read all: {0:F1} times as fast as MemoryPack", other / read));
    }

    // What a program without Changed keeps of a unit.
    struct Shown {
        uint id, owner;
        int x, y, hp;
        byte[] name;
        internal bool Update(Unit u) {
            var now = u.name.Utf8;
            if (id == u.id && owner == u.owner && x == u.x && y == u.y && hp == u.hp && now.SequenceEqual(name)) return false;
            id = u.id;
            owner = u.owner;
            x = u.x;
            y = u.y;
            hp = u.hp;
            if (!now.SequenceEqual(name)) name = now.ToArray();
            return true;
        }
    }

    static void ReadAll(WorldView world) {
        long sum = 0;
        foreach (Unit u in world.units) {
            var name = u.name.Utf8;
            sum += u.id + u.owner + u.x + u.y + u.hp + name.Length + name[0];
        }
        sink = sum;
    }
    static void tick_(this WorldView world, ulong tick) => world.tick = tick;

    static void Require(bool ok) {
        if (!ok) throw new InvalidOperationException("a message was refused");
    }
}
