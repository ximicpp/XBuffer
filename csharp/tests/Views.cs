using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using Game;
using XBufferNet;

// What a view does when the buffer changes under it, wrong use, and the
// checks of development builds.
internal static class Views {
    internal static void Run() {
        Follow();
        End();
        Misuse();
        Receiving();
        Checks();
        NoGarbage();
        Errors();
        Console.WriteLine("ok  views, wrong use, checks, no garbage");
    }

    static void Follow() {
        Test.Doing = "views follow their element";
        using var buffer = XBuffer<Kitchen>.Create();
        var k = buffer.Root;
        var hero = k.heroes.Add();
        hero.id = 1;
        hero.name.Set("a name in a block of its own");
        var name = hero.name;
        for (uint i = 2; i <= 500; ++i) {
            var next = k.heroes.Add();
            next.id = i;
        }
        hero.power = 9;
        Test.Require(k.heroes[0].power == 9 && name.ToString() == "a name in a block of its own", "growth");
        var last = k.heroes[499];
        k.heroes.RemoveAt(3);
        Test.Require(last.id == 500, "a removal before it");
        k.heroes.Insert(0);
        Test.Require(last.id == 500 && hero.id == 1, "an insertion before it");
        buffer.Relayout();
        Test.Require(last.id == 500 && hero.id == 1 && name.ToString() == "a name in a block of its own", "a relayout");

        // The entries of a map.
        var found = k.by_name.GetOrAdd("m");
        found.id = 77;
        foreach (string key in new[] { "a", "z", "b", "a long key that takes a block of its own" }) k.by_name.GetOrAdd(key).id_(1);
        k.by_name.Remove("a");
        Test.Require(found.id == 77 && k.by_name["m"].id == 77, "map entries");

        // The right side of an assignment may grow the buffer.
        int Grow() {
            for (int i = 0; i < 2000; ++i) k.lines.Add().Set("text that takes a block of its own");
            return 5;
        }
        hero.id = (uint)Grow();
        Test.Require(hero.id == 5 && k.heroes[1].id == 5, "the element moved while the value was made");

        // A loop sees the elements that were there, even if it adds some.
        int seen = 0;
        foreach (var h in k.heroes) {
            if (seen++ % 100 == 0) k.heroes.Insert(0);
            Test.Require(h.id == (uint)(seen switch { 1 => 0, 2 => 5, 3 => 2, 4 => 3, _ => seen }), "a loop");
        }
        Test.Require(seen == 500, "a loop over a list that grows");
    }
    static void id_(this Hero hero, uint id) => hero.id = id;

    static void End() {
        Test.Doing = "views end";
        var buffer = XBuffer<Kitchen>.Create();
        var k = buffer.Root;
        for (int i = 0; i < 20; ++i) k.heroes.Add();
        var gone = k.heroes[10];
        k.heroes.RemoveAt(10);
        Test.Throws<InvalidOperationException>(() => _ = gone.id, "a removed element");
        gone = k.heroes[5];
        k.heroes.Clear();
        Test.Throws<InvalidOperationException>(() => gone.name.Set("x"), "an element of a cleared list");

        k.maybe_name.Emplace().Set("there");
        Test.Require(k.maybe_name.TryGetValue(out var held) && held.ToString() == "there", "an optional");
        k.maybe_name.Reset();
        Test.Require(!k.maybe_name.TryGetValue(out held), "an empty optional");
        Test.Throws<InvalidOperationException>(() => _ = held.Length, "the view of nothing");

        var wire = buffer.Wire.ToArray();
        Test.Require(buffer.Load(wire) == XError.Ok, "a message");
        Test.Throws<InvalidOperationException>(() => k.i32 = 1, "the root from before a message");
        k = buffer.Root;
        buffer.Reset();
        Test.Throws<InvalidOperationException>(() => _ = k.i32, "the root from before Reset");
        k = buffer.Root;
        buffer.Dispose();
        buffer.Dispose();
        Test.Throws<InvalidOperationException>(() => _ = k.i32, "a disposed buffer");
        Test.Throws<ObjectDisposedException>(() => _ = buffer.Root, "a disposed buffer");
        // Its control block belongs to the next one now.
        using var next = XBuffer<Kitchen>.Create();
        Test.Throws<InvalidOperationException>(() => _ = k.i32, "a disposed buffer whose place was taken");

        // Deltas: the root's fields stay, elements end.
        using var sender = XBuffer<Kitchen>.Create();
        using var baseline = new XDeltaBaseline();
        using var receiver = new XBuffer<Kitchen>(XLink.FromServer);
        sender.Root.heroes.Add();
        Test.Require(receiver.ApplyDelta(sender.SaveDelta(baseline)) == XError.Ok, "the first delta");
        var root = receiver.Root;
        var heroes = root.heroes;
        var first = heroes[0];
        sender.Root.i32_(77);
        sender.Root.heroes[0].id_(6);
        Test.Require(receiver.ApplyDelta(sender.SaveDelta(baseline)) == XError.Ok, "the second delta");
        Test.Require(root.i32 == 77 && heroes[0].id == 6, "views of the root's fields after a delta");
        Test.Throws<InvalidOperationException>(() => _ = first.id, "an element from before a delta");
        Test.Require(sender.SaveDelta(baseline).Length == 0, "nothing changed");
        sender.Root.i32_(78);
        sender.SaveDelta(baseline);
        sender.Root.i32_(79);
        Test.Require(receiver.ApplyDelta(sender.SaveDelta(baseline)) == XError.DeltaBaseMismatch && root.i32 == 77, "a delta was lost");
        baseline.Reset();
        Test.Require(receiver.ApplyDelta(sender.SaveDelta(baseline)) == XError.Ok && receiver.Root.i32 == 79, "a new stream");
        Test.Throws<InvalidOperationException>(() => _ = root.i32, "the root from before the new stream");

        // A client keeps the root for as long as it is connected, a delta for each tick.
        root = receiver.Root;
        heroes = root.heroes;
        first = heroes[0];
        for (int tick = 1; tick <= 70000; ++tick) {
            sender.Root.i32_(tick);
            if (receiver.ApplyDelta(sender.SaveDelta(baseline)) != XError.Ok || root.i32 != tick || heroes[0].id != 6)
                Test.Require(false, "the root after many deltas: " + tick);
        }
        Test.Throws<InvalidOperationException>(() => _ = first.id, "an element from before many deltas");
    }
    static void i32_(this Kitchen k, int value) => k.i32 = value;

    static void Misuse() {
        Test.Doing = "wrong use";
        using var buffer = XBuffer<Kitchen>.Create();
        var k = buffer.Root;
        k.scores.Add(1);
        k.lines.Add();
        k.quests.Set(3, 4);
        Test.Throws<ArgumentOutOfRangeException>(() => _ = k.scores[1], "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => _ = k.scores[-1], "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => k.scores.Set(1, 1), "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => k.scores.Insert(2, 1), "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => k.scores.RemoveAt(1), "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => k.scores.Reserve(-1), "a capacity");
        Test.Throws<ArgumentOutOfRangeException>(() => _ = k.lines[1], "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => _ = k.tags[2], "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => k.quad.Set(4, 0), "an index");
        Test.Throws<ArgumentOutOfRangeException>(() => _ = k.item.rolls[3], "an index");
        Test.Throws<KeyNotFoundException>(() => _ = k.quests[4], "a key");
        Test.Throws<KeyNotFoundException>(() => _ = k.stats["none"], "a key");
        Test.Require(!k.by_id.TryGetValue(1, out var nobody), "a key");
        Test.Throws<InvalidOperationException>(() => _ = nobody.id, "the view of nothing");
        Test.Throws<ArgumentException>(() => k.by_price.Set(float.NaN, 1), "NaN as a key");
        Test.Require(!k.by_price.ContainsKey(float.NaN) && k.by_price.Count == 0, "NaN as a key");
        k.@event = new Heal { amount = 3 };
        Test.Throws<InvalidOperationException>(() => _ = k.@event.AsDamage, "another alternative");
        Test.Throws<InvalidOperationException>(() => _ = k.maybe.Value, "no value");
        Test.Throws<ArgumentNullException>(() => k.title.Set((string)null), "no string");

        using var small = XBuffer<Kitchen>.Create(8192);
        Test.Throws<XBufferException>(() => small.Root.title.Set(new string('x', 9000)), "the maximum capacity");
        try {
            small.Root.title.Set(new string('x', 9000));
        } catch (XBufferException e) {
            Test.Require(e.Error == XError.CapacityExceeded && e.Message.StartsWith("XBuffer: CapacityExceeded: ") &&
                         e.Message.Contains("maximumCapacity"), "what to do about the maximum capacity");
        }
        small.Root.title.Set("still usable");
        Test.Require(small.Verify() == XError.Ok && small.Root.title.ToString() == "still usable", "after a refusal");
        Test.Throws<XBufferException>(() => new XBuffer<Kitchen>(XLink.FromClient, 8192).Prepare(9000), "the maximum capacity");
    }

    static void Receiving() {
        Test.Doing = "receiving";
        using var buffer = new XBuffer<Kitchen>(XLink.FromServer);
        Test.Require(!buffer.HasRoot && buffer.Verify() == XError.NoRoot, "a new buffer has no root");
        Test.Throws<InvalidOperationException>(() => _ = buffer.Root, "no root");
        Test.Throws<InvalidOperationException>(() => _ = buffer.Wire.Length, "nothing to send");
        using var source = XBuffer<Kitchen>.Create();
        source.Root.title.Set("h\u00e9llo, \u4e16");
        Test.Require(buffer.Load(source.Wire) == XError.Ok && buffer.Root.title.ToString() == "h\u00e9llo, \u4e16", "text");
        using var other = XBuffer<Tick>.Create();
        Test.Require(buffer.Load(other.Wire) == XError.RootTypeMismatch && !buffer.HasRoot, "another type");
        using var cpp = new Peer();
        Test.Require(buffer.Load(default) == cpp.Load(default) && !buffer.HasRoot, "no bytes: " + cpp.Load(default));

        // A server that outgrew this side's maximum raises it, a client does not.
        for (int i = 0; i < 1000; ++i) source.Root.lines.Add().Set("text that takes a block of its own");
        using var server = new XBuffer<Kitchen>(XLink.FromServer, 8192);
        using var client = new XBuffer<Kitchen>(XLink.FromClient, 8192);
        Test.Require(server.Load(source.Wire) == XError.Ok, "a large message of a server");
        Test.Require(client.Load(source.Wire) == XError.CapacityExceeded, "a large message of a client");

        // Only the full check looks into the content.
        var bad = source.Wire.ToArray();
        bad.AsSpan(40 + 48, 1).Fill(7);     // Kitchen.flag, a bool
        Test.Require(server.Load(bad) == XError.Ok, "from a server: the header is checked");
        using var strict = new XBuffer<Kitchen>(XLink.FromClient);
        Test.Require(strict.Load(bad) == XError.InvalidPayload, "from a client: all is checked");

        // Deltas come from a server.
        Test.Throws<InvalidOperationException>(() => strict.ApplyDelta(default), "a delta of a client");
        Test.Throws<InvalidOperationException>(() => source.ApplyDelta(default), "a delta into a message made here");
    }

    static void Checks() {
        Test.Doing = "checks of development builds";
        bool before = XChecks.Enabled;
        XChecks.Enabled = true;
        try {
            using var buffer = XBuffer<Kitchen>.Create();
            var k = buffer.Root;
            k.bits.Add(true);
            k.lines.Add().Set("text that takes a block of its own");
            var stale = k.bits.Span;
            // The list moves; its old place becomes free, and free space is zero.
            for (int i = 0; i < 100; ++i) k.bits.Add(true);
            stale[0] = true;
            bool found = false;
            try {
                _ = buffer.Wire;
            } catch (XBufferException) {
                found = true;
            }
            Test.Require(found, "a write through an old Span was not found");

            var report = XChecks.Report;
            string leaked = null;
            XChecks.Report = message => leaked = message;
            Leak();
            for (int i = 0; i < 10 && leaked == null; ++i) {
                GC.Collect();
                GC.WaitForPendingFinalizers();
            }
            XChecks.Report = report;
            Test.Require(leaked != null && leaked.Contains("Tick"), "a buffer that was not disposed is not reported");
        } finally {
            XChecks.Enabled = before;
        }
    }
    [MethodImpl(MethodImplOptions.NoInlining)]
    static void Leak() => XBuffer<Tick>.Create();

    // Receive, read, change, send, deltas: nothing for the garbage collector.
    static void NoGarbage() {
        Test.Doing = "no garbage";
        using var source = XBuffer<Kitchen>.Create();
        var r = new Random(1);
        var text = new byte[20];
        for (int i = 0; i < 2000; ++i) Ops.Edit(source, r.Next(70), r.Next(1000), r.Next(24), r.Next(1000), text.AsSpan(0, r.Next(20)));
        var wire = source.Wire.ToArray();
        using var buffer = new XBuffer<Kitchen>(XLink.FromServer);
        using var replica = new XBuffer<Kitchen>(XLink.FromServer);
        using var baseline = new XDeltaBaseline();
        long total = 0;
        for (int round = 0; round < 3; ++round) {   // the first ones build tables and compile
            long start = GC.GetAllocatedBytesForCurrentThread();
            for (int n = 0; n < 20; ++n) {
                wire.CopyTo(buffer.Prepare(wire.Length));
                Test.Require(buffer.Commit(wire.Length) == XError.Ok, "a message");
                Ops.Digest(buffer.Root);
                for (int op = 0; op < 70; ++op) Ops.Edit(buffer, op, n * 7, n % 24, n * 31, text.AsSpan(0, n));
                Test.Require(replica.ApplyDelta(buffer.SaveDelta(baseline, true)) == XError.Ok, "a delta");
                total += buffer.Wire.Length;
            }
            total = GC.GetAllocatedBytesForCurrentThread() - start;
        }
        Test.Require(total == 0, total + " bytes of garbage");
    }

    // XError has the names and numbers of XErrc.
    static void Errors() {
        Test.Doing = "XError";
        int named = 0;
        for (int number = 0; number < 1024; ++number) {
            string cpp = Peer.ErrorName(number);
            string mine = Enum.IsDefined(typeof(XError), number) ? ((XError)number).ToString() : null;
            Test.Require(mine?.ToLowerInvariant() == cpp?.Replace("_", ""), number + " is " + cpp + " in C++ and " + mine + " in C#");
            if (cpp != null) ++named;
        }
        Test.Require(named > 20 && Enum.GetValues(typeof(XError)).Length == named, "the names");
    }
}
