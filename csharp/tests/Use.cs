using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using Game;
using XBufferNet;

// The rules of docs/CSHARP.md: when a view is valid, wrong use, receiving, the handshake, the checks of development builds,
// and that nothing makes garbage.
internal static class Use {
    internal static void Run() {
        Edits();
        EditsOfValues();
        Views();
        WrongUse();
        EndedInside();
        Receiving();
        Deltas();
        Handshake();
        Leaks();
        NoGarbage();
        Errors();
        Console.WriteLine("ok  edits, views, wrong use, receiving, deltas, handshake, no garbage");
    }
    const string Long = "text that takes a block of its own";

    static void Edits() {
        Test.Doing = "edits";
        using var buffer = new XBuffer<Kitchen>();
        Test.Require(buffer.Root.i32 == -5 && buffer.Root.hero.marks[2] == 9 && buffer.Root.mode == Mode.run, "the start of C++");
        Test.Require(Item.Default.count == 1 && Item.Default.mark.kind == 7, "Default");
        Test.Require(buffer.MemoryBytes == 0, "a new buffer takes no memory");

        Test.Require(buffer.Edit(k => {
            k.i32 = 1;
            // It is a part of the outer one.
            Test.Require(buffer.Edit(inner => inner.lines.Add().Set(Long)) == XError.Ok, "an Edit inside an Edit");
            Test.Require(k.lines[0].ToString() == Long, "a view from before the inner Edit");
        }) == XError.Ok, "an Edit");
        Test.Require(buffer.Root.i32 == 1 && buffer.Root.lines.Count == 1, "after the Edit");

        // What was done until the exception stays.
        Test.Throws<FormatException>(() => buffer.Edit(k => {
            k.i32 = 2;
            throw new FormatException();
        }), "the exception of the function");
        Test.Require(buffer.Root.i32 == 2 && buffer.Edit(k => k.i32 = 3) == XError.Ok, "after an exception");

        buffer.SetLimit(2000);
        Test.Require(buffer.Edit(k => k.title.Set(new string('x', 3000))) == XError.OverLimit, "a limit");
        Test.Require(buffer.Root.title.Length == 3000 && buffer.Pack().Length > 3000, "the change is done all the same");
        Test.Require(buffer.Edit(k => k.title.Clear()) == XError.Ok, "within the limit again");

        using var other = new XBuffer<Kitchen>();
        other.CopyFrom(buffer);
        Test.Require(other.Pack().SequenceEqual(buffer.Pack()) && other.Borrow().Length == other.SizeBytes, "a copy");
        // From one buffer to another, and from a list to itself.
        other.Edit(k => {
            k.lines.Add().CopyFrom(buffer.Root.lines[0]);
            k.scores.AddRange(stackalloc int[] { 1, 2, 3 });
            k.scores.AddRange(k.scores.Span);
            k.title.Set(k.lines[1].Utf8.Slice(5));
            k.title.Append(k.title.Utf8);
        });
        Test.Require(other.Root.lines[1].ToString() == Long && other.Root.scores.Count == 6 && other.Root.scores[5] == 3, "copies");
        Test.Require(other.Root.title.ToString() == Long.Substring(5) + Long.Substring(5), "a part of the same buffer");
        other.Clear();
        Test.Require(other.Root.i32 == -5 && other.Root.lines.Count == 0, "Clear");
        other.Reserve(10000);
        Test.Require(other.MemoryBytes >= 10000, "Reserve");

        // EditSpan, a loop that changes the list, and values that are changed as a whole.
        other.Edit(k => {
            k.scores.Resize(10);
            var scores = k.scores.EditSpan;
            for (int i = 0; i < scores.Length; ++i) scores[i] = i;
            int seen = 0;
            foreach (int x in k.scores) {
                if (seen++ < 5) k.scores.Add(x);
            }
            Test.Require(seen == 15, "a loop over a list that grows");
            Test.Require(k.scores.RemoveAll(x => x < 5) == 10 && k.scores[0] == 5, "RemoveAll");
            k.items.Add(Item.Default);
            var item = k.items[0];
            item.price = 7;
            k.items.Set(0, item);
            k.quad.EditSpan.Fill(3);
        });
        Test.Require(other.Root.items[0].price.Value == 7 && other.Root.quad[3] == 3, "values");

        // Keys as C# strings, and in order.
        other.Edit(k => {
            foreach (string key in new[] { "b", "h\u00e9llo", "a", Long, "" }) k.stats.Set(key, key.Length);
            k.by_name.GetOrAdd("m").id = 5;
        });
        var keys = new List<string>();
        foreach (var (key, value) in other.Root.stats) keys.Add(key.ToString() + value);
        Test.Require(string.Join(" ", keys) == "0 a1 b1 h\u00e9llo5 " + Long + Long.Length, "the order of the keys");
        Test.Require(other.Root.stats["h\u00e9llo"] == 5 && other.Root.stats.TryGetValue("b", out int one) && one == 1, "a key");
        Test.Require(other.Root.by_name["m"].id == 5 && !other.Root.by_name.ContainsKey("n"), "a key");
    }

    // An Edit that only writes values does not call the core, which hears of it later or in the middle.
    static void EditsOfValues() {
        Test.Doing = "edits of values";
        bool checks = XChecks.Enabled;
        XChecks.Enabled = false;
        using var a = new XBuffer<Kitchen>();
        using var b = new XBuffer<Kitchen>();
        XChecks.Enabled = checks;
        a.Edit(k => k.lines.Add().Set(Long));
        b.CopyFrom(a);
        var before = a.Root;
        Test.Require(a.Edit(k => k.i32 = 1) == XError.Ok && a.Root.i32 == 1, "a value");
        Test.Throws<InvalidOperationException>(() => _ = before.i32, "a view from before the Edit");
        Test.Require(a.Borrow().Length == a.SizeBytes && !a.Borrow().SequenceEqual(b.Borrow()), "the image after the Edit");
        b.Edit(k => k.i32 = 1);
        Test.Require(a.Borrow().SequenceEqual(b.Borrow()) && a.Pack().SequenceEqual(b.Pack()), "the same Edit of a copy");

        Kitchen inside = default;
        Test.Throws<FormatException>(() => a.Edit(k => {
            inside = k;
            k.i32 = 2;
            throw new FormatException();
        }), "the exception of the function");
        Test.Require(a.Root.i32 == 2, "what was done until the exception");
        Test.Throws<InvalidOperationException>(() => inside.i32 = 3, "a view from inside the Edit");

        // Inside the Edit the buffer is busy, and the values that it has written stay.
        var receiver = new XReceiver(XLink.Trusted, 100000);
        var message = b.Pack().ToArray();
        a.Edit(k => {
            k.i32 = 4;
            Test.Require(receiver.Load(a, message) == XError.Busy, "Load inside the Edit");
            k.u32 = 5;
            Test.Throws<XBufferException>(() => a.CopyFrom(b), "CopyFrom inside the Edit");
            Test.Throws<XBufferException>(() => a.Borrow(), "Borrow inside the Edit");
        });
        Test.Require(a.Root.i32 == 4 && a.Root.u32 == 5, "the values after the Edit");

        // Two buffers, of which the core hears in either order.
        foreach (bool outer_first in new[] { true, false }) {
            a.Edit(x => {
                x.i32 = 6;
                b.Edit(y => {
                    y.i32 = 7;
                    if (outer_first) x.lines.Add().Set(Long);
                    y.lines.Add().Set(Long);
                    for (int i = 0; i < 100; ++i) (i % 3 != 0 ? x : y).lines.Add().Set(Long + i);
                });
                x.lines.Add().Set("last");
            });
            Test.Require(a.Root.i32 == 6 && b.Root.i32 == 7 && a.Root.lines[a.Root.lines.Count - 1].ToString() == "last", "two Edits");
            Test.Require(b.Root.lines[b.Root.lines.Count - 1].ToString() == Long + 99, "the inner Edit");
        }
        Test.Require(a.Root.lines.Count == 1 + 1 + 2 * (66 + 1) && b.Root.lines.Count == 1 + 2 * (1 + 34), "both lists");

        // The limit counts the content without the room that the image has to spare.
        int content = a.Pack().Length;
        Test.Require(content < a.SizeBytes, "room to spare");
        a.SetLimit(content - 8);
        Test.Require(a.Edit(k => k.i32 = 8) == XError.OverLimit && a.Root.i32 == 8, "over a limit that is new");
        a.SetLimit(content);
        Test.Require(a.Edit(k => k.i32 = 9) == XError.Ok && a.Root.i32 == 9, "a limit that is just large enough");
    }

    static void Views() {
        Test.Doing = "views";
        var buffer = new XBuffer<Kitchen>();
        Hero outside = default;
        Kitchen before = buffer.Root;
        Test.Require(before.i32 == -5, "the root");
        buffer.Edit(k => {
            Test.Throws<InvalidOperationException>(() => _ = before.i32, "a view from before the Edit");
            k.heroes.Add().name.Set(Long);
            outside = k.heroes[0];
            Test.Require(buffer.Root.heroes[0].name.ToString() == Long, "Root inside the Edit");
        });
        Test.Throws<InvalidOperationException>(() => _ = outside.id, "a view from inside the Edit");
        Test.Throws<InvalidOperationException>(() => _ = before.i32, "a view from before the Edit");

        // Reading changes nothing: all views stay.
        var root = buffer.Root;
        var name = root.heroes[0].name;
        _ = buffer.Pack();
        _ = buffer.Borrow();
        Test.Require(name.ToString() == Long && root.i32 == -5, "views after Pack and Borrow");

        var receiver = new XReceiver(XLink.Trusted, 100000);
        Test.Require(receiver.Load(buffer, buffer.Pack()) == XError.Ok, "a message");
        Test.Throws<InvalidOperationException>(() => _ = root.i32, "a view from before a message");
        root = buffer.Root;
        Test.Require(receiver.Load(buffer, new byte[100]) == XError.WrongType && root.i32 == -5, "a refused message changes nothing");
        buffer.Clear();
        Test.Throws<InvalidOperationException>(() => _ = root.i32, "a view from before Clear");

        root = buffer.Root;
        buffer.Edit(k => Test.Throws<XBufferException>(() => buffer.Dispose(), "Dispose inside the Edit"));
        root = buffer.Root;
        buffer.Dispose();
        buffer.Dispose();
        Test.Throws<InvalidOperationException>(() => _ = root.i32, "a view of a disposed buffer");
        Test.Throws<ObjectDisposedException>(() => _ = buffer.Root, "a disposed buffer");
        using var next = new XBuffer<Kitchen>();    // it can have the control block of the other one
        Test.Throws<InvalidOperationException>(() => _ = root.i32, "a view of a disposed buffer");
    }

    static void WrongUse() {
        Test.Doing = "wrong use";
        using var buffer = new XBuffer<Kitchen>();
        var root = buffer.Root;
        Test.Throws<InvalidOperationException>(() => root.i32 = 1, "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.scores.Add(1), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.scores.Clear(), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.lines.Add(), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.title.Set("x"), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.quests.Set(1, 1), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.by_id.GetOrAdd(1), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.quad.Set(1, 1), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.maybe_name.Emplace(), "a change outside of Edit");
        Test.Throws<InvalidOperationException>(() => root.hero.CopyFrom(root.pair[0]), "a change outside of Edit");
        Test.Require(!root.quests.TryGetValue(3, out _) && !root.maybe.HasValue, "nothing changed");

        buffer.Edit(k => {
            k.scores.Add(1);
            k.lines.Add();
            k.quests.Set(3, 4);
            Test.Throws<ArgumentOutOfRangeException>(() => _ = k.scores[1], "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => _ = k.scores[-1], "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => k.scores.Set(1, 1), "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => k.scores.Insert(2, 1), "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => k.scores.RemoveAt(1), "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => k.scores.RemoveRange(0, 2), "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => k.scores.Reserve(-1), "a number of elements");
            Test.Throws<ArgumentOutOfRangeException>(() => k.scores.Resize(-1), "a number of elements");
            Test.Throws<ArgumentOutOfRangeException>(() => _ = k.lines[1], "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => _ = k.tags[2], "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => k.quad.Set(4, 0), "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => _ = k.item.rolls[3], "an index");
            Test.Throws<ArgumentOutOfRangeException>(() => k.quests.RemoveAt(1), "an index");
            Test.Throws<NotSupportedException>(() => _ = k.items.EditSpan.Length, "a Span over values with an XOptional");
            Test.Throws<InvalidOperationException>(() => k.scores.RemoveAll(x => {
                k.scores.Add(1);
                return false;
            }), "RemoveAll with a function that changes the list");
            Test.Throws<XBufferException>(() => buffer.Pack(), "Pack inside the Edit");
            Test.Throws<XBufferException>(() => buffer.Clear(), "Clear inside the Edit");
            Test.Require(new XReceiver(XLink.Trusted, 1000).Load(buffer, new byte[100]) == XError.Busy, "Load inside the Edit");
        });
        root = buffer.Root;
        Test.Throws<KeyNotFoundException>(() => _ = root.quests[4], "a key");
        Test.Throws<KeyNotFoundException>(() => _ = root.stats["none"], "a key");
        Test.Require(!root.by_id.TryGetValue(1, out var nobody), "a key");
        Test.Throws<InvalidOperationException>(() => _ = nobody.id, "the view of nothing");
        Test.Require(!root.maybe_hero.TryGetValue(out nobody), "an empty optional");
        Test.Throws<InvalidOperationException>(() => _ = nobody.id, "the view of nothing");
        Test.Throws<InvalidOperationException>(() => _ = root.maybe.Value, "no value");
        Test.Throws<InvalidOperationException>(() => _ = root.maybe_hero.Value, "no value");
        Test.Throws<ArgumentNullException>(() => buffer.Edit(k => k.title.Set((string)null)), "no string");
        Test.Throws<ArgumentNullException>(() => buffer.Edit(null), "no function");
        Test.Throws<ArgumentOutOfRangeException>(() => new XBuffer<Kitchen>(-1), "a limit");
    }

    // Development builds: an element that is gone, or that its container has moved, inside the same Edit.
    static void EndedInside() {
        Test.Doing = "views that end inside an Edit";
        bool before = XChecks.Enabled;
        XChecks.Enabled = true;
        using var buffer = new XBuffer<Kitchen>();
        XChecks.Enabled = before;
        buffer.Edit(k => {
            for (uint i = 0; i < 20; ++i) k.heroes.Add().id = i;
            var third = k.heroes[3];
            var tenth = k.heroes[10];
            var heroes = k.heroes;
            k.heroes.RemoveAt(10);
            Test.Require(third.id == 3 && heroes.Count == 19, "an element in front of it, and the list itself");
            Test.Throws<InvalidOperationException>(() => _ = tenth.id, "a removed element");
            third.name.Set(Long);
            Test.Require(k.i32 == -5 && third.name.ToString() == Long, "a string that grows moves nothing");
            var name = third.name;
            k.heroes.Insert(0);
            Test.Throws<InvalidOperationException>(() => _ = third.id, "an element that has moved");
            Test.Throws<InvalidOperationException>(() => name.Set("x"), "a field of an element that has moved");
            third = k.heroes[4];
            Test.Require(third.name.ToString() == Long, "taken again");
            k.heroes.Reserve(1000);
            Test.Throws<InvalidOperationException>(() => _ = third.id, "a list that moved into a larger block");
            third = k.heroes[4];
            k.heroes.Clear();
            Test.Throws<InvalidOperationException>(() => _ = third.id, "an element of a cleared list");

            // Lists in lists: what lies below goes as well.
            var row = k.grid.Add();
            row.Add(1);
            Test.Require(row.Count == 1, "the list that was added to");
            k.grid.RemoveAt(0);
            Test.Throws<InvalidOperationException>(() => row.Add(2), "a removed list");
            var held = k.maybe_hero.Emplace();
            held.id = 5;
            k.maybe_hero.Reset();
            Test.Throws<InvalidOperationException>(() => held.name.Set("x"), "a field of an optional that has no value any more");

            // A new key ends the views of all entries.
            for (uint i = 0; i < 8; ++i) k.by_id.GetOrAdd(i * 2).id = i;
            var entry = k.by_id[8];
            Test.Require(k.by_id.GetOrAdd(8).id == 4 && entry.id == 4, "a key that was there");
            k.by_id.GetOrAdd(1);
            Test.Throws<InvalidOperationException>(() => _ = entry.id, "an entry beside a new one");
            entry = k.by_id[8];
            Test.Require(!k.by_id.Remove(3) && entry.id == 4, "a key that was not there");
            k.by_id.Remove(2);
            Test.Throws<InvalidOperationException>(() => _ = entry.id, "an entry beside a removed one");
        });
    }

    static void Receiving() {
        Test.Doing = "receiving";
        using var source = new XBuffer<Kitchen>();
        source.Edit(k => {
            k.title.Set("h\u00e9llo, \u4e16");
            k.scores.Add(1);
        });
        var trusted = new XReceiver(XLink.Trusted, 100000);
        var untrusted = new XReceiver(XLink.Untrusted, 100000);
        using var buffer = new XBuffer<Kitchen>();
        foreach (var receiver in new[] { trusted, untrusted }) {
            Test.Require(receiver.Load(buffer, source.Pack()) == XError.Ok && buffer.Root.title.ToString() == "h\u00e9llo, \u4e16", "text");
            Test.Require(receiver.Load(buffer, default) == XError.Damaged, "no bytes");
            using var other = new XBuffer<Tick>();
            Test.Require(receiver.Load(buffer, other.Pack()) == XError.WrongType, "another message");
            Test.Require(new XReceiver(XLink.Trusted, 100).Load(buffer, source.Pack()) == XError.OverLimit, "the limit of the receiver");
            Test.Require(receiver.Load(buffer, source.Pack().Slice(0, source.Pack().Length - 8)) == XError.Damaged, "a part of a message");
            Test.Require(buffer.Root.scores.Count == 1, "a refused message changes nothing");
        }
        Test.Require(trusted.Load(buffer, source.Borrow()) == XError.Ok, "an image from a server");
        Test.Require(untrusted.Load(buffer, source.Borrow()) == XError.NotCompact, "an image from a client");
        var bad = source.Pack().ToArray();
        bad[32 + 48] = 7;       // Kitchen.flag, a bool
        Test.Require(untrusted.Load(buffer, bad) == XError.Damaged, "all of a message from a client is checked");

        // In place.
        var message = source.Pack().ToArray();
        Test.Require(untrusted.Prepare(buffer, message.Length, out var room) == XError.Ok && room.Length == message.Length, "room");
        Test.Require(buffer.Root.scores.Count == 0, "the buffer is empty until the message is there");
        message.CopyTo(room);
        Test.Require(untrusted.Commit(buffer, message.Length) == XError.Ok && buffer.Root.scores.Count == 1, "a message in place");
        Test.Require(untrusted.Commit(buffer, message.Length) == XError.WrongType, "a second Commit");
        Test.Require(untrusted.Prepare(buffer, 1 << 20, out room) == XError.OverLimit && room.Length == 0, "the limit of the receiver");

        Span<byte> small = stackalloc byte[10];
        Test.Require(!source.TryPack(small, out int bytes) && bytes == message.Length, "too little room for TryPack");
        var enough = new byte[source.PackRoom];
        Test.Require(source.TryPack(enough, out bytes) && enough.AsSpan(0, bytes).SequenceEqual(message), "TryPack");
    }

    static void Deltas() {
        Test.Doing = "deltas";
        const int Limit = 100000;
        using var source = new XBuffer<Kitchen>();
        using var sender = new XDeltaSender<Kitchen>();
        using var target = new XBuffer<Kitchen>();
        var receiver = new XDeltaReceiver<Kitchen>();
        try {
            sender.Whole();
            Test.Require(false, "Whole before Next");
        } catch (XBufferException e) {
            Test.Require(e.Error == XError.NeedWhole, "Whole before Next");
        }
        source.Edit(k => k.title.Set(Long));
        var frame = sender.Next(source);
        Test.Require(frame.IsWhole && !frame.IsEmpty, "the first frame is whole");
        Test.Require(receiver.Apply(target, frame.Bytes, 100) == XError.OverLimit && target.Root.title.Length == 0, "the limit");
        Test.Require(receiver.Apply(target, frame.Bytes, Limit) == XError.Ok && target.Root.title.ToString() == Long, "a whole frame");

        source.Edit(k => k.u32 = 77);
        var title = target.Root.title;
        frame = sender.Next(source);
        Test.Require(!frame.IsWhole && !frame.IsEmpty && frame.Bytes.Length < 30, "a small change");
        var bytes = frame.Bytes.ToArray();
        Test.Require(receiver.Apply(target, bytes.AsSpan(0, bytes.Length - 1), Limit) == XError.Damaged && target.Root.u32 != 77, "a part");
        Test.Require(title.ToString() == Long, "a refused frame ends no view");
        Test.Require(receiver.Apply(target, bytes, Limit) == XError.Ok && target.Root.u32 == 77, "the change");
        Test.Throws<InvalidOperationException>(() => title.ToString(), "a view from before the delta");
        Test.Require(receiver.Apply(target, bytes, Limit) == XError.NeedWhole, "the same frame again");

        // Nothing new; and a receiver that joins, whose frame the others do not notice.
        Test.Require(sender.Next(source).IsEmpty, "no change");
        using var joined = new XBuffer<Kitchen>();
        var second = new XDeltaReceiver<Kitchen>();
        frame = sender.Whole();
        Test.Require(frame.IsWhole && second.Apply(joined, frame.Bytes, Limit) == XError.Ok && joined.Root.u32 == 77, "Whole");
        source.Edit(k => k.scores.Add(5));
        bytes = sender.Next(source).Bytes.ToArray();
        Test.Require(receiver.Apply(target, bytes, Limit) == XError.Ok && second.Apply(joined, bytes, Limit) == XError.Ok, "two receivers");
        Test.Require(target.Root.scores[0] == 5 && joined.Root.scores[0] == 5, "what two receivers have");

        target.Edit(k => k.u32 = 1);
        source.Edit(k => k.u32 = 2);
        Test.Require(receiver.Apply(target, sender.Next(source).Bytes, Limit) == XError.NeedWhole, "a buffer that was changed in between");
        sender.Restart();
        frame = sender.Next(source);
        Test.Require(frame.IsWhole && receiver.Apply(target, frame.Bytes, Limit) == XError.Ok && target.Root.u32 == 2, "after Restart");
        source.Edit(k => {
            try {
                sender.Next(source);
                Test.Require(false, "Next inside an Edit");
            } catch (XBufferException e) {
                Test.Require(e.Error == XError.Busy, "Next inside an Edit");
            }
        });
        sender.Dispose();
        Test.Throws<ObjectDisposedException>(() => sender.Next(source), "a sender that is disposed");
    }

    static void Handshake() {
        Test.Doing = "the handshake";
        // C++ knows the first version of Profile, which goes together with the second one.
        var mine = new XHandshake().Add<Kitchen>().Add<Profile>().Add<WorldView>();
        Test.Require(Peer.CheckHello(mine.Hello()) == XError.Ok, "C++ about the hello of C#");
        Test.Require(mine.Check(Peer.Hello(), out var different) == XError.Ok && different.Length == 0, "C# about the hello of C++");
        Test.Require(new XHandshake().Add<Tick>().Check(Peer.Hello(), out different) == XError.Ok, "a message that C++ does not have");
        var hello = Peer.Hello();
        hello[hello.Length - 5] ^= 1;   // in the fingerprint of the last message
        Test.Require(mine.Check(hello, out different) == XError.WrongType && different.Length == 1 && different[0] == "game.WorldView",
                     "another version of a message");
        Test.Require(mine.Check(new byte[] { 1, 2, 3 }, out different) == XError.Damaged, "no hello");
    }

    static void Leaks() {
        Test.Doing = "a buffer that was not disposed";
        bool before = XChecks.Enabled;
        XChecks.Enabled = true;
        var report = XChecks.Report;
        string leaked = null;
        XChecks.Report = message => leaked = message;
        Leak();
        for (int i = 0; i < 10 && leaked == null; ++i) {
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
        XChecks.Report = report;
        XChecks.Enabled = before;
        Test.Require(leaked != null && leaked.Contains("Tick"), "it is not reported");
    }
    [MethodImpl(MethodImplOptions.NoInlining)]
    static void Leak() => new XBuffer<Tick>();

    // Receive, read, change, send: nothing for the garbage collector.
    static void NoGarbage() {
        Test.Doing = "no garbage";
        var changes = new Change[Ops.Count];
        var texts = new byte[20 * Ops.Count];
        for (int op = 0; op < changes.Length; ++op)
            changes[op] = new Change { op = op == 45 || op == 49 ? 0 : op, i = op * 7, j = op % 24, v = op * 31, length = op % 20 };
        using var source = new XBuffer<Kitchen>();
        Ops.Edit(source, changes, changes.Length, texts);
        var message = source.Pack().ToArray();
        using var buffer = new XBuffer<Kitchen>();
        var receiver = new XReceiver(XLink.Untrusted, 1 << 20);
        using var sender = new XDeltaSender<Kitchen>();
        using var follower = new XBuffer<Kitchen>();
        var deltas = new XDeltaReceiver<Kitchen>();
        long total = 0;
        for (int round = 0; round < 3; ++round) {   // the first ones make types and compile
            long start = GC.GetAllocatedBytesForCurrentThread();
            for (int n = 0; n < 20; ++n) {
                Test.Require(receiver.Prepare(buffer, message.Length, out var room) == XError.Ok, "room");
                message.CopyTo(room);
                Test.Require(receiver.Commit(buffer, message.Length) == XError.Ok, "a message");
                Ops.Digest(buffer.Root);
                Ops.Edit(buffer, changes, changes.Length, texts);
                total += buffer.Borrow().Length + buffer.Pack().Length;
                Test.Require(deltas.Apply(follower, sender.Next(buffer).Bytes, 1 << 20) == XError.Ok, "a delta");
            }
            total = GC.GetAllocatedBytesForCurrentThread() - start;
        }
        Test.Require(total == 0, total + " bytes of garbage");
    }

    // XError has the names and numbers of XErrc.
    static void Errors() {
        Test.Doing = "XError";
        int named = 0;
        for (int number = 0; number < 255; ++number) {
            string cpp = Peer.ErrorName(number);
            string mine = Enum.IsDefined(typeof(XError), number) ? ((XError)number).ToString() : null;
            Test.Require(mine?.ToLowerInvariant() == cpp?.Replace("_", ""), number + " is " + cpp + " in C++ and " + mine + " in C#");
            if (cpp != null) ++named;
        }
        Test.Require(named == Enum.GetValues(typeof(XError)).Length - 1, "the names");
    }
}
