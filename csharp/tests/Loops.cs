using System;
using System.Collections.Generic;
using Game;
using XBufferNet;

// Loops that change the buffer they go through, against a list of what was
// there: each element that was there when the loop began comes once, in order,
// and one that was removed since throws when it is read.
internal static class Loops {
    internal static void Run() {
        Test.Doing = "loops that change the buffer";
        int gone = 0;
        for (int seed = 1; seed <= 300; ++seed) gone += Random(seed);
        Test.Require(gone > 1000, "too few elements were removed ahead of a loop");
        Whole();
        Ended();
        Others();
        Console.WriteLine("ok  loops that change what they go through");
    }

    static int Random(int seed) {
        var r = new Random(seed);
        using var buffer = XBuffer<Kitchen>.Create();
        var k = buffer.Root;
        var ids = new List<uint>();     // of k.heroes, as they are now
        uint last = 0;
        void Add(int at) {
            k.heroes.Insert(at).id = ++last;
            ids.Insert(at, last);
        }
        for (int n = r.Next(300); n > 0; --n) Add(ids.Count);
        // How often a step changes something, and whether that may be the elements to come.
        int rare = 1 << r.Next(6);
        bool ahead = r.Next(2) == 0;
        var began = ids.ToArray();
        var views = new Hero[began.Length];     // each finds its element for itself
        for (int i = 0; i < views.Length; ++i) views[i] = k.heroes[i];
        int step = 0, gone = 0;
        foreach (Hero hero in k.heroes) {
            uint id = began[step++];
            bool there = ids.Contains(id);
            Test.Require(Reads(hero, id) == there, "element " + step + " of seed " + seed);
            Test.Require(Reads(views[step - 1], id) == there, "the view of element " + step + " of seed " + seed);
            if (!there) ++gone;
            for (int n = r.Next(rare) == 0 ? r.Next(4) : 0; n > 0; --n) {
                int here = Math.Max(0, ids.IndexOf(id)), places = ahead ? ids.Count : Math.Min(here + 1, ids.Count);
                switch (r.Next(9)) {
                    case 0: case 1: Add(r.Next(places + (ahead ? 1 : 0))); break;
                    case 2: case 3:
                        if (places == 0) break;
                        int at = r.Next(places);
                        k.heroes.RemoveAt(at);
                        ids.RemoveAt(at);
                        break;
                    case 4: Add(ids.Count); break;
                    case 5: k.lines.Insert(0).Set("text that takes a block of its own"); break;
                    case 6: if (there && ids.Contains(id)) hero.name.Set("a name in a block of its own"); break;
                    case 7: k.scores.Reserve(k.scores.Count + 100); break;
                    case 8:
                        if (r.Next(4) == 0) buffer.Relayout();
                        if (r.Next(400) != 0) break;
                        k.heroes.Clear();
                        ids.Clear();
                        break;
                }
            }
            Test.Require(Reads(hero, id) == ids.Contains(id), "element " + step + " after a change, seed " + seed);
        }
        Test.Require(step == began.Length, "the number of steps, seed " + seed);
        step = 0;
        foreach (Hero hero in k.heroes) Test.Require(hero.id == ids[step++], "the content, seed " + seed);
        Test.Require(step == ids.Count, "the number of elements, seed " + seed);
        return gone;
    }
    static bool Reads(Hero hero, uint id) {
        try {
            Test.Require(hero.id == id, "a loop reads another element");
            return true;
        } catch (InvalidOperationException) {
            return false;
        }
    }

    // A loop may see more moves than the core keeps, as long as the elements
    // to come stay side by side.
    static void Whole() {
        using var buffer = XBuffer<Kitchen>.Create();
        var k = buffer.Root;
        for (uint i = 0; i < 500; ++i) k.heroes.Add().id = i;
        uint next = 0;
        foreach (Hero hero in k.heroes) {
            Test.Require(hero.id == next++, "a loop with very many changes");
            for (int i = 0; i < 100; ++i) {
                k.lines.Insert(0);
                k.lines.Insert(1);
                k.lines.RemoveAt(0);
                k.lines.RemoveAt(0);
            }
            k.heroes.Insert(0);
            Test.Require(hero.id == next - 1, "a loop with very many changes");
        }
        Test.Require(next == 500 && k.heroes.Count == 1000, "a loop with very many changes");
    }

    // The content or the buffer goes: the loop still ends, and no element reads.
    static void Ended() {
        foreach (bool dispose in new[] { false, true }) {
            var buffer = XBuffer<Kitchen>.Create();
            for (uint i = 0; i < 10; ++i) buffer.Root.heroes.Add().id = i;
            int steps = 0;
            foreach (Hero hero in buffer.Root.heroes) {
                Test.Require(Reads(hero, (uint)steps) == steps < 5, "a loop over content that is gone");
                if (++steps != 5) continue;
                if (dispose) buffer.Dispose();
                else buffer.Reset();
            }
            Test.Require(steps == 10, "a loop over content that is gone");
            buffer.Dispose();
        }
        // A message arrives: elements from before a delta have ended.
        using (var sender = XBuffer<Kitchen>.Create())
        using (var baseline = new XDeltaBaseline())
        using (var receiver = new XBuffer<Kitchen>(XLink.FromServer)) {
            for (uint i = 0; i < 10; ++i) sender.Root.heroes.Add().id = i;
            Test.Require(receiver.ApplyDelta(sender.SaveDelta(baseline)) == XError.Ok, "a delta");
            uint steps = 0;
            foreach (Hero hero in receiver.Root.heroes) {
                Test.Require(Reads(hero, steps) == steps < 5, "a loop while a delta arrives");
                if (++steps != 5) continue;
                sender.Root.heroes[7].name.Set("another name");
                Test.Require(receiver.ApplyDelta(sender.SaveDelta(baseline)) == XError.Ok, "a delta");
            }
            Test.Require(steps == 10, "a loop while a delta arrives");
        }
        // Why an old view does not read any more.
        using var kept = XBuffer<Kitchen>.Create();
        var first = kept.Root.heroes.Add();
        for (int i = 0; i < 70000; ++i) {
            kept.Root.lines.Insert(0);
            kept.Root.lines.Insert(0);
            kept.Root.lines.Clear();
        }
        Test.Require(Reason(first).Contains("too old"), "an old view: " + Reason(first));
        first = kept.Root.heroes[0];
        kept.Reset();
        Test.Require(Reason(first).Contains("replaced"), "a view of other content: " + Reason(first));
    }
    static string Reason(Hero hero) {
        try {
            return "it reads " + hero.id;
        } catch (InvalidOperationException e) {
            return e.Message;
        }
    }

    // Those that look at their container again at each step, one that moves
    // while they go through it.
    static void Others() {
        using var buffer = XBuffer<Kitchen>.Create();
        var k = buffer.Root;
        void Change(int i) {
            k.heroes.Insert(0);
            k.grid.Insert(i % 2);
            k.groups.GetOrAdd((short)-i);
        }
        var hero = k.heroes.Add();
        var row = k.grid.Add();
        var group = k.groups.GetOrAdd(1);
        for (int i = 0; i < 100; ++i) {
            hero.bag.Add(new Item { id = (uint)i });
            row.Add(i);
            group.Add(i);
            k.quests.Set((uint)i, i);
            k.by_id.GetOrAdd((uint)i).id = (uint)i;
            k.stats.Set("key " + (char)(i + 40), i);
            k.aliases.GetOrAdd("key " + (char)(i + 40)).Set("value " + i);
            k.words.Add("key " + (char)(i + 40));
            k.ids.Add((uint)i);
        }
        int steps = 0;
        foreach (Item item in hero.bag) {
            Test.Require(item.id == steps, "the items of an element that moves");
            Change(++steps);
        }
        Test.Require(steps == 100, "the items of an element that moves");
        steps = 0;
        foreach (int number in row) {
            Test.Require(number == steps, "a row that moves");
            Change(++steps);
            if (steps < 50) row.Add(steps + 99);        // seen as well
        }
        Test.Require(steps == 149, "a row that moves");
        steps = 0;
        foreach (long number in group) {
            Test.Require(number == steps, "a value of a map that moves");
            Change(100 + ++steps);
        }
        Test.Require(steps == 100, "a value of a map that moves");
        steps = 0;
        foreach (var (key, value) in k.quests) {
            Test.Require(key == steps && value == steps, "a map");
            Change(200 + ++steps);
        }
        Test.Require(steps == 100, "a map");
        steps = 0;
        foreach (var (key, value) in k.by_id) {
            Test.Require(key == steps && value.id == steps, "a map of records");
            Change(300 + ++steps);
        }
        Test.Require(steps == 100, "a map of records");
        steps = 0;
        foreach (var (key, value) in k.stats) {
            Test.Require(key.ToString() == "key " + (char)(steps + 40) && value == steps, "a map with string keys");
            Change(400 + ++steps);
        }
        Test.Require(steps == 100, "a map with string keys");
        steps = 0;
        foreach (var (key, value) in k.aliases) {
            Test.Require(key.ToString() == "key " + (char)(steps + 40) && value.ToString() == "value " + steps, "a map of strings");
            Change(500 + ++steps);
        }
        Test.Require(steps == 100, "a map of strings");
        steps = 0;
        foreach (var word in k.words) {
            Test.Require(word.ToString() == "key " + (char)(steps + 40), "a set of strings");
            Change(600 + ++steps);
        }
        Test.Require(steps == 100, "a set of strings");
        steps = 0;
        foreach (uint id in k.ids) {
            Test.Require(id == steps, "a set of numbers");
            Change(700 + ++steps);
            buffer.Relayout();
            if (steps < 50) k.ids.Add((uint)steps + 99);        // seen as well
        }
        Test.Require(steps == 149, "a set of numbers");
        for (int i = 0; i < 4; ++i) hero.marks.Set(i, (ushort)(i + 150));
        foreach (ushort mark in hero.marks) {
            Test.Require(mark == ++steps, "an array of an element that moves");
            Change(900 + steps);
        }
        Test.Require(steps == 153, "an array of an element that moves");
        k.heroes.Clear();
        Test.Throws<InvalidOperationException>(() => { foreach (Item item in hero.bag) { } }, "the items of an element that is gone");
    }
}
