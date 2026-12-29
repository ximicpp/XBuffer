using System;
using System.Buffers;
using System.Collections.Generic;
using System.Diagnostics;
using Game;
using XBufferNet;

// The time and the garbage of what a client does with a WorldView: receive it, read it, change it, send it on. MemoryPack does
// the same with the same units.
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
        print = _ => { };
        Shared(200);
        print = Console.WriteLine;
        Shared(200);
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
    static readonly byte[] Renamed = System.Text.Encoding.UTF8.GetBytes("Renamed Commander of the North");

    // What the changes need beside the root; as a state it makes no garbage.
    struct Work {
        internal PackedWorld from;
        internal byte[][] names;
        internal int at;
    }

    static void Fill(WorldView world, Work w) {
        world.tick = w.from.tick;
        var units = world.units;
        units.Clear();
        units.Reserve(w.from.units.Count);
        for (int i = 0; i < w.from.units.Count; ++i) {
            var from = w.from.units[i];
            var unit = units.Add();
            unit.id = from.id;
            unit.owner = from.owner;
            unit.x = from.x;
            unit.y = from.y;
            unit.hp = from.hp;
            unit.name.Set(w.names[i]);
        }
    }

    static void Units(int units, int milliseconds) {
        var packed = new PackedWorld { tick = 7, units = new List<PackedUnit>() };
        var names = new byte[units][];
        for (int i = 0; i < units; ++i) {
            packed.units.Add(new PackedUnit { id = (uint)i + 1, owner = (uint)i % 50, x = i * 3, y = i * 5, hp = 100 + i % 100, name = NameOf(i) });
            names[i] = System.Text.Encoding.UTF8.GetBytes(NameOf(i));
        }
        var all = new Work { from = packed, names = names };
        var one = new Work { at = units / 2 };
        using var source = new XBuffer<WorldView>();
        source.Edit(all, static (world, w) => Fill(world, w));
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
            sink = buffer.Root.units[one.at].hp;
        });

        // ---- changing and sending
        Time("receive, change one hp, send", milliseconds, () => {
            Require(fromServer.Load(buffer, wire));
            buffer.Edit(one, static (world, w) => {
                var unit = world.units[w.at];
                unit.hp -= 3;
            });
            sink = buffer.Borrow().Length;
        });
        Time("receive, rename every tenth, send", milliseconds, () => {
            Require(fromServer.Load(buffer, wire));
            buffer.Edit(one, static (world, w) => {
                var units = world.units;
                for (int i = 0; i < units.Count; i += 10) units[i].name.Set(Renamed);
            });
            sink = buffer.Borrow().Length;
        });
        Time("fill, send", milliseconds, () => {
            source.Edit(all, static (world, w) => Fill(world, w));
            sink = source.Borrow().Length;
        });
        Time("pack", milliseconds, () => sink = source.Pack().Length);
        Time("remove a unit, add one with a long name", milliseconds, () => buffer.Edit(one, static (world, w) => {
            var units = world.units;
            for (int i = 0; i < 100; ++i) {
                units.RemoveAt(units.Count - 1);
                var unit = units.Add();
                unit.id = 5;
                unit.name.Set(Renamed);
            }
        }), 100);

        // ---- deltas
        using var sender = new XDeltaSender<WorldView>();
        using var follower = new XBuffer<WorldView>();
        var receiver = new XDeltaReceiver<WorldView>();
        Require(fromServer.Load(source, wire));     // without the room that filling it has left
        Require(receiver.Apply(follower, sender.Next(source).Bytes, 1 << 26));
        int turn = 0;
        Time("change one hp, make and apply the delta", milliseconds, () => {
            source.Edit(turn += 7, static (world, turn) => {
                var all = world.units;
                var unit = all[turn % all.Count];
                unit.hp ^= 1;
            });
            Require(receiver.Apply(follower, sender.Next(source).Bytes, 1 << 26));
        });
        Time("change 3% of the units, make and apply the delta", milliseconds, () => {
            source.Edit(0, static (world, _) => {
                var all = world.units;
                for (int i = 0; i < all.Count; i += 33) {
                    var unit = all[i];
                    unit.x ^= 1;
                    unit.hp ^= 1;
                }
            });
            Require(receiver.Apply(follower, sender.Next(source).Bytes, 1 << 26));
        });

        using var kitchen = new XBuffer<Kitchen>();
        Time("add an int", milliseconds, () => kitchen.Edit(one, static (k, w) => {
            var scores = k.scores;
            scores.Clear();
            for (int i = 0; i < 1000; ++i) scores.Add(i);
        }), 1000);
        kitchen.Edit(static k => {
            for (uint i = 0; i < 1000; ++i) k.quests.Set(i * 3, (int)i);
        });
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
            kept.units[one.at].hp -= 3;
            output.Clear();
            PackedWorld.Write(kept, output);
        });
        print(string.Format("  receive, read all: {0:F1} times as fast as MemoryPack", other / read));
    }

    // A buffer that C++ and C# change in the same memory, next to one that only C# has. The smallest changes: what is left is
    // the way from one side to the other.
    static void Shared(int milliseconds) {
        print("a buffer of C++ that C# changes too");
        using var cpp = new SharedPeer();
        using var mine = XBuffer<Kitchen>.Attach(cpp.Handle);
        using var own = new XBuffer<Kitchen>();
        own.Edit(static k => k.scores.Add(1));
        mine.Edit(static k => k.scores.Add(1));
        void One(string what, Action work) => Time(what, milliseconds, () => {
            for (int i = 0; i < 1000; ++i) work();
        }, 1000);
        One("C# changes a value of its own buffer", () => own.Edit(1, static (k, by) => k.i32 += by));
        One("C# changes a value of the shared one", () => mine.Edit(1, static (k, by) => k.i32 += by));
        One("C++ changes it, called from C#", () => cpp.Add(1));
        One("C# and C++ in turn", () => {
            mine.Edit(1, static (k, by) => k.i32 += by);
            cpp.Add(1);
        });
        Time("C# and C++ in turn, all in one Edit", milliseconds, () => mine.Edit(cpp, static (k, cpp) => {
            for (int i = 0; i < 1000; ++i) {
                k.i32 += 1;
                cpp.Add(1);
            }
        }), 1000);
        One("C# adds a text and removes it, own buffer", () => own.Edit(1, static (k, _) => {
            k.lines.Add().Set(Renamed);
            k.lines.RemoveAt(0);
        }));
        One("C# adds a text and removes it, shared one", () => mine.Edit(1, static (k, _) => {
            k.lines.Add().Set(Renamed);
            k.lines.RemoveAt(0);
        }));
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
