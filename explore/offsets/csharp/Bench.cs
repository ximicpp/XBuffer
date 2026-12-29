using System;
using System.Diagnostics;
using System.Text;
using Game;
using XBufferNet;

static unsafe class Bench {
    static long sink;
    static bool quiet;
    static double Time(Action work, int each = 1) {
        var watch = Stopwatch.StartNew();
        int count = 0;
        do { work(); ++count; } while (watch.ElapsedMilliseconds < (quiet ? 30 : 8));
        count = Math.Max(1, count / 2);
        double best = double.MaxValue;
        for (int round = 0; round < (quiet ? 4 : 25); ++round) {
            long start = Stopwatch.GetTimestamp();
            for (int i = 0; i < count; ++i) work();
            best = Math.Min(best, (Stopwatch.GetTimestamp() - start) * 1e9 / Stopwatch.Frequency / count / each);
        }
        return best;
    }
    static void Row(string what, params double[] t) {
        if (quiet) return;
        Console.Write($"  {what,-44}");
        foreach (double x in t) Console.Write($"{x,10:F1}");
        Console.WriteLine();
    }
    static string NameOf(int i) => i % 2 != 0 ? "Archer Captain " + i : "u" + i;
    static readonly byte[] Renamed = Encoding.UTF8.GetBytes("Renamed Commander of the North");
    struct W { internal byte[][] names; internal int at; }

    static void Fill(WorldView world, W w) {
        world.tick = 7;
        var units = world.units;
        units.Clear();
        units.Reserve(w.names.Length);
        for (int i = 0; i < w.names.Length; ++i) {
            var u = units.Add();
            u.id = (uint)i + 1; u.owner = (uint)i % 50; u.x = i * 3; u.y = i * 5; u.hp = 100 + i % 100;
            u.name.Set(w.names[i]);
        }
    }
    static void Fill(Offs.World world, byte[][] names, bool reserve = true) {
        world.tick = 7;
        var units = world.units;
        units.Clear();
        if (reserve) units.Reserve(names.Length);
        for (int i = 0; i < names.Length; ++i) {
            var u = units.Add();
            u.id = (uint)i + 1; u.owner = (uint)i % 50; u.x = i * 3; u.y = i * 5; u.hp = 100 + i % 100;
            u.name.Set(names[i]);
        }
    }
    static void ReadAll(WorldView world) {
        long sum = 0;
        foreach (var u in world.units) { var name = u.name.Utf8; sum += u.id + u.owner + u.x + u.y + u.hp + name.Length + name[0]; }
        sink = sum;
    }
    static void ReadAll(Offs.World world) {
        long sum = 0;
        foreach (var u in world.units) { var name = u.name.Utf8; sum += u.id + u.owner + u.x + u.y + u.hp + name.Length + name[0]; }
        sink = sum;
    }
    static void Need(bool b) { if (!b) throw new Exception("wrong"); }
    static void All(int n) {
        var names = new byte[n][];
        for (int i = 0; i < n; ++i) names[i] = Encoding.UTF8.GetBytes(NameOf(i));
        var w = new W { names = names, at = n / 2 };
        var lib = new XBuffer<WorldView>();
        lib.Edit(w, static (world, w) => Fill(world, w));
        var libWire = lib.Pack().ToArray();
        var off = new Offs.Message();
        Fill(off.Root, names);
        var offWire = off.Pack().ToArray();
        off.Load(offWire, true);
        ReadAll(lib.Root); long a = sink; ReadAll(off.Root); Need(a == sink);
        if (!quiet) Console.WriteLine($"{n} units, {libWire.Length} and {offWire.Length} bytes;  library, offsets, further ways");
        var trusted = new XReceiver(XLink.Trusted, 1 << 26);
        var client = new XReceiver(XLink.Untrusted, 1 << 26);
        void L(XError e) => Need(e == XError.Ok);
        int m = w.at;
        Row("receive, read all", Time(() => { L(trusted.Load(lib, libWire)); ReadAll(lib.Root); }), Time(() => { off.Load(offWire, false); ReadAll(off.Root); }));
        Row("read all", Time(() => ReadAll(lib.Root)), Time(() => ReadAll(off.Root)));
        Row("receive with the full check, read all", Time(() => { L(client.Load(lib, libWire)); ReadAll(lib.Root); }), Time(() => { off.Load(offWire, true); ReadAll(off.Root); }));
        Row("receive, read one field", Time(() => { L(trusted.Load(lib, libWire)); sink = lib.Root.units[m].hp; }), Time(() => { off.Load(offWire, false); sink = off.Root.units[m].hp; }));
        Row("receive, change one hp, send", Time(() => {
            L(trusted.Load(lib, libWire));
            lib.Edit(w, static (world, w) => { var u = world.units[w.at]; u.hp -= 3; });
            sink = lib.Borrow().Length;
        }), Time(() => { off.Load(offWire, false); var u = off.Root.units[m]; u.hp -= 3; sink = off.Bytes().Length; }));
        Row("receive, rename every tenth, send", Time(() => {
            L(trusted.Load(lib, libWire));
            lib.Edit(w, static (world, w) => { var units = world.units; for (int i = 0; i < units.Count; i += 10) units[i].name.Set(Renamed); });
            sink = lib.Borrow().Length;
        }), Time(() => { off.Load(offWire, false); var units = off.Root.units; for (int i = 0; i < units.Count; i += 10) units[i].name.Set(Renamed); sink = off.Bytes().Length; }));
        double fill = Time(() => { lib.Edit(w, static (world, w) => Fill(world, w)); sink = lib.Borrow().Length; });
        Offs.C.Mode = 0;
        double f0 = Time(() => { Fill(off.Root, names); sink = off.Bytes().Length; });
        double f3 = Time(() => { Fill(off.Root, names, false); sink = off.Bytes().Length; });
        Offs.C.Mode = 1;
        double f1 = Time(() => { Fill(off.Root, names); sink = off.Bytes().Length; });
        Offs.C.Mode = 2;
        double f2 = Time(() => { Fill(off.Root, names); sink = off.Bytes().Length; });
        Offs.C.Mode = 0;
        Row("fill, send [C#, quick call, plain call]", fill, f0, f1, f2);
        Row("pack", Time(() => sink = lib.Pack().Length), Time(() => sink = off.Pack().Length));
        Row("remove a unit, add one with a long name", Time(() => lib.Edit(w, static (world, w) => {
            var units = world.units;
            for (int i = 0; i < 100; ++i) { units.RemoveAt(units.Count - 1); var u = units.Add(); u.id = 5; u.name.Set(Renamed); }
        }), 100), Time(() => {
            var units = off.Root.units;
            for (int i = 0; i < 100; ++i) { units.Pop(); var u = units.Add(); u.id = 5; u.name.Set(Renamed); }
        }, 100));
        var kitchen = new XBuffer<Kitchen>();
        var other = new Offs.Message();
        Row("add an int", Time(() => kitchen.Edit(0, static (k, _) => { var s = k.scores; s.Clear(); for (int i = 0; i < 1000; ++i) s.Add(i); }), 1000),
            Time(() => { var s = other.Root.scores; s.Clear(); for (int i = 0; i < 1000; ++i) s.Add(i); }, 1000));
        kitchen.Edit(static k => { for (uint i = 0; i < 1000; ++i) k.quests.Set(i * 3, (int)i); });
        Offs.N.ob_quests(other.Control);
        Row("find a key in a map of 1000", Time(() => { var q = kitchen.Root.quests; for (uint i = 0; i < 1000; ++i) sink = q[i * 7 % 1000 * 3]; }, 1000),
            Time(() => { var q = other.Root.quests; for (uint i = 0; i < 1000; ++i) sink = q[i * 7 % 1000 * 3]; }, 1000));
        Row("nothing: a quick call, a plain call", 0, Time(() => { for (int i = 0; i < 1000; ++i) Offs.N.ob_nothing_quick(null); }, 1000), Time(() => { for (int i = 0; i < 1000; ++i) Offs.N.ob_nothing(null); }, 1000));
    }
    static void Main() {
        XChecks.Enabled = false;
        quiet = true; All(20); All(1000);
        System.Threading.Thread.Sleep(300);
        All(20);
        quiet = false; All(20); All(1000);
    }
}
