using System;
using System.Collections.Generic;
using System.Text;
using Game;
using XBufferNet;

// What the deltas changed: after one delta, exactly what XDeltaChanges says in
// C++; over several, nothing is left out that has another value than before.
internal static class Changes {
    internal static void Run(int seeds, int steps) {
        int deltas = 0, exact = 0, rounds = 0;
        for (int seed = 0; seed < seeds; ++seed) {
            var r = new Random(seed);
            using var source = new Peer();
            using var cpp = new Peer();
            using var each = new XBuffer<Kitchen>(XLink.FromServer);    // clears after every delta
            using var some = new XBuffer<Kitchen>(XLink.FromClient);    // clears now and then
            Dictionary<string, ulong> then = null;
            for (int step = 0; step < steps; ++step) {
                Test.Doing = "changes, seed " + seed + ", step " + step;
                for (int n = r.Next(1, 5); n != 0; --n) {
                    int op = r.Next(Ops.Count + 1);
                    if (op == 70 && r.Next(4) != 0 || op == Ops.Count && r.Next(8) != 0) op = 41;     // clear and lay out less often
                    source.Edit(op, r.Next(1000), r.Next(24), r.Next(100000), Differential.Text(r));
                }
                var delta = source.Delta(r.Next(4) == 0).ToArray();
                if (delta.Length == 0) continue;
                ++deltas;
                Test.Require(cpp.Apply(delta) == XError.Ok && each.ApplyDelta(delta) == XError.Ok && some.ApplyDelta(delta) == XError.Ok, "a delta is refused");
                string told = Told(each), expected = cpp.Changes(delta);
                Test.Require(told == expected, "C++ says\n" + expected + "\nand C#\n" + told);
                if (!each.HasChanged(each.Root.words) || !each.HasChanged(each.Root.by_id)) ++exact;
                each.ClearChanges();
                Test.Require(!each.HasChanged(each.Root), "there are changes after ClearChanges");
                if (r.Next(4) != 0) continue;
                Compare(some, then);
                some.ClearChanges();
                then = Values(some.Root);
                ++rounds;
            }
        }
        Test.Require(exact > deltas / 2, "too much counts as changed");
        Whole();
        Misuse();
        Garbage();
        Console.WriteLine("ok  what " + deltas + " deltas changed, as in C++, and what several did, " + rounds + " times");
    }

    // The text of native/peer.cpp, Told.
    static string Told(XBuffer<Kitchen> b) {
        var s = new StringBuilder();
        void Value<V>(V view) where V : unmanaged, IXView<V> => s.Append(b.HasChanged(view) ? '1' : '0');
        void All(XChanges changes) {
            foreach (int i in changes) s.Append(i).Append(' ');
        }
        void List<L>(L list) where L : unmanaged, IXView<L>, IXList {
            s.Append(b.HasChanged(list) ? '[' : '(');
            All(b.Changed(list));
        }
        void Array(XChanges changes) {      // an array is no view: it changed when an element did
            int at = s.Length;
            All(changes);
            s.Insert(at, s.Length != at ? '[' : '(');
        }
        void Hero(Hero h) {
            Value(h);
            Value(h.name);
            List(h.bag);
            Array(b.Changed(h.marks));
        }
        var k = b.Root;
        Value(k);
        Hero(k.hero);
        Value(k.title);
        Array(b.Changed(k.quad));
        Array(b.Changed(k.path));
        Array(b.Changed(k.tags));
        Array(b.Changed(k.switches));
        Value(k.maybe_name);
        Value(k.maybe_hero);
        if (k.maybe_name.HasValue) Value(k.maybe_name.Value);
        if (k.maybe_hero.HasValue) Hero(k.maybe_hero.Value);
        List(k.scores);
        List(k.doubles);
        List(k.letters);
        List(k.bits);
        List(k.modes);
        List(k.items);
        List(k.maybes);
        List(k.events);
        List(k.triples);
        List(k.lines);
        List(k.grid);
        List(k.heroes);
        foreach (XString line in k.lines) Value(line);
        foreach (XVector<int> row in k.grid) List(row);
        foreach (Hero h in k.heroes) Hero(h);
        List(k.ids);
        List(k.mode_set);
        List(k.small);
        List(k.ports);
        List(k.ledger);
        List(k.guids);
        List(k.points);
        List(k.words);
        List(k.quests);
        List(k.weights);
        List(k.by_price);
        List(k.by_level);
        List(k.by_id);
        List(k.groups);
        List(k.stats);
        List(k.totals);
        List(k.by_name);
        List(k.aliases);
        foreach (var (_, h) in k.by_id) Hero(h);
        foreach (var (_, group) in k.groups) List(group);
        foreach (var (_, h) in k.by_name) Hero(h);
        foreach (var (_, alias) in k.aliases) Value(alias);
        return s.ToString();
    }

    // Some of the content, by name: a hash of each element, and the size of each list.
    static Dictionary<string, ulong> Values(Kitchen k) {
        var all = new Dictionary<string, ulong>();
        Visit(k, (name, hash, _) => all.Add(name, hash));
        return all;
    }
    static void Compare(XBuffer<Kitchen> b, Dictionary<string, ulong> then) {
        Visit(b.Root, (name, hash, changed) => {
            bool differs = then == null || !then.TryGetValue(name, out ulong was) || was != hash;
            Test.Require(!differs || changed(b), name + " has another value and does not count as changed");
        });
    }
    static void Visit(Kitchen k, Action<string, ulong, Func<XBuffer<Kitchen>, bool>> visit) {
        void Value<V>(string name, V view, ulong hash) where V : unmanaged, IXView<V> => visit(name, hash, b => b.HasChanged(view));
        void List<L>(string name, L list, int count, Func<int, ulong> hash) where L : unmanaged, IXView<L>, IXList {
            Value(name, list, (ulong)count);
            for (int n = 0; n < count; ++n) {
                int i = n;
                visit(name + "[" + i + "]", hash(i), b => {
                    foreach (int at in b.Changed(list))
                        if (at == i) return true;
                    return false;
                });
            }
        }
        Value("title", k.title, Ops.Hash(k.title));
        Value("hero", k.hero, Ops.Hash(k.hero));
        Value("maybe_hero", k.maybe_hero, k.maybe_hero.TryGetValue(out Hero held) ? Ops.Hash(held) : 0);
        if (k.maybe_hero.HasValue) Value("maybe_hero.Value", held, Ops.Hash(held));
        if (k.maybe_name.HasValue) Value("maybe_name.Value", k.maybe_name.Value, Ops.Hash(k.maybe_name.Value));
        List("scores", k.scores, k.scores.Count, i => (ulong)k.scores[i]);
        List("lines", k.lines, k.lines.Count, i => Ops.Hash(k.lines[i]));
        List("grid", k.grid, k.grid.Count, i => Ops.Hash(k.grid[i]));
        List("heroes", k.heroes, k.heroes.Count, i => Ops.Hash(k.heroes[i]));
        List("ids", k.ids, k.ids.Count, i => k.ids[i]);
        List("quests", k.quests, k.quests.Count, i => (ulong)k.quests.KeyAt(i) << 32 | (uint)k.quests.ValueAt(i));
        List("by_id", k.by_id, k.by_id.Count, i => Ops.Hash(k.by_id.ValueAt(i)));
        List("by_name", k.by_name, k.by_name.Count, i => Ops.Hash(k.by_name.ValueAt(i)));
        List("aliases", k.aliases, k.aliases.Count, i => Ops.Hash(k.aliases.ValueAt(i)));
    }

    static void id_(this Hero hero, uint id) => hero.id = id;
    static List<int> All(XChanges changes) {
        var all = new List<int>();
        foreach (int i in changes) all.Add(i);
        return all;
    }
    static void Same(XChanges changes, params int[] expected) {
        var all = All(changes);
        Test.Require(all.Count == expected.Length && string.Join(",", all) == string.Join(",", expected),
                     "changed: " + string.Join(",", all) + ", not " + string.Join(",", expected));
    }

    // When everything counts as changed, and when it stops.
    static void Whole() {
        Test.Doing = "changes: messages, keys and refused deltas";
        using var source = XBuffer<Kitchen>.Create();
        using var baseline = new XDeltaBaseline();
        using var client = new XBuffer<Kitchen>(XLink.FromServer);
        byte[] Next(Action<Kitchen> change) {
            change(source.Root);
            return source.SaveDelta(baseline).ToArray();
        }
        void Apply(Action<Kitchen> change) => Test.Require(client.ApplyDelta(Next(change)) == XError.Ok, "a delta is refused");
        Apply(k => { for (int i = 0; i < 5; ++i) k.heroes.Add().id = (uint)i; });
        Same(client.Changed(client.Root.heroes), 0, 1, 2, 3, 4);
        Apply(k => k.heroes[3].name.Set("three"));
        Same(client.Changed(client.Root.heroes), 0, 1, 2, 3, 4);        // never cleared
        client.ClearChanges();
        Same(client.Changed(client.Root.heroes));
        // Exact from the first delta after ClearChanges, and over several.
        Apply(k => k.heroes[3].name.Set("a name on the heap"));
        Same(client.Changed(client.Root.heroes), 3);
        Apply(k => { var hero = k.heroes[1]; hero.power = 2; });
        Same(client.Changed(client.Root.heroes), 1, 3);
        Test.Require(client.HasChanged(client.Root.heroes[3].name) && !client.HasChanged(client.Root.heroes[1].name) &&
                     !client.HasChanged(client.Root.title), "the wrong names changed");
        // A delta that is refused changes nothing.
        Next(k => k.heroes[0].id_(9));
        Test.Require(client.ApplyDelta(Next(k => k.heroes[2].id_(9))) == XError.DeltaBaseMismatch, "a lost delta goes unnoticed");
        Same(client.Changed(client.Root.heroes), 1, 3);
        // A new stream, then another message.
        client.ClearChanges();
        baseline.Reset();
        Apply(k => { });
        Same(client.Changed(client.Root.heroes), 0, 1, 2, 3, 4);
        client.ClearChanges();
        Apply(k => k.heroes[4].id_(7));
        Same(client.Changed(client.Root.heroes), 4);
        client.ClearChanges();
        Test.Require(client.Load(source.Wire) == XError.Ok, "a message is refused");
        Same(client.Changed(client.Root.heroes), 0, 1, 2, 3, 4);
        client.ClearChanges();
        Same(client.Changed(client.Root.heroes));
        // What this side changes itself: everything, once elements have moved.
        client.Root.heroes.RemoveAt(0);
        Same(client.Changed(client.Root.heroes), 0, 1, 2, 3);
    }

    static void Misuse() {
        Test.Doing = "changes: misuse";
        using var a = XBuffer<Kitchen>.Create();
        using var b = XBuffer<Kitchen>.Create();
        a.ClearChanges();
        Test.Throws<ArgumentException>(() => a.Changed(b.Root.heroes), "a list of another buffer");
        Test.Throws<ArgumentException>(() => a.HasChanged(b.Root), "a view of another buffer");
        Test.Require(!a.Root.by_id.TryGetValue(1, out Hero nothing), "a hero in an empty map");
        Test.Throws<InvalidOperationException>(() => a.HasChanged(nothing), "a view of nothing");
        var hero = a.Root.heroes.Add();
        a.Root.heroes.RemoveAt(0);
        Test.Throws<InvalidOperationException>(() => a.HasChanged(hero), "a removed element");
        a.Root.heroes.Add();
        // The buffer ends in the loop.
        int seen = 0;
        foreach (int _ in a.Changed(a.Root.heroes)) {
            ++seen;
            a.Dispose();
        }
        Test.Require(seen == 1, "a loop over the changes of a buffer that ends in it");
        Test.Throws<ObjectDisposedException>(() => a.ClearChanges(), "a disposed buffer");
        using var empty = new XBuffer<Kitchen>(XLink.FromServer);
        empty.ClearChanges();
    }

    static void Garbage() {
        Test.Doing = "changes: garbage";
        using var source = XBuffer<Kitchen>.Create();
        using var baseline = new XDeltaBaseline();
        using var client = new XBuffer<Kitchen>(XLink.FromServer);
        for (int i = 0; i < 1000; ++i) source.Root.heroes.Add();
        int seen = 0;
        long before = 0;
        for (int round = 0; round < 50; ++round) {
            if (round == 25) before = GC.GetAllocatedBytesForCurrentThread();
            for (int i = round; i < 1000; i += 100) source.Root.heroes[i].id_((uint)round + 1);
            Test.Require(client.ApplyDelta(source.SaveDelta(baseline)) == XError.Ok, "a delta is refused");
            foreach (int i in client.Changed(client.Root.heroes)) seen += client.HasChanged(client.Root.heroes[i]) ? 1 : 0;
            client.ClearChanges();
        }
        long garbage = GC.GetAllocatedBytesForCurrentThread() - before;
        Test.Require(garbage == 0, garbage + " bytes of garbage");
        Test.Require(seen == 1000 + 49 * 10, seen + " heroes changed");
    }
}
