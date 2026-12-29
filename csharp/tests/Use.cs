using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Threading;
using Game;
using XBufferNet;

// The rules of docs/CSHARP.md: changes, when a view is valid, wrong use, a message that two sides share, transactions, deltas,
// receiving, the handshake, the checks of development builds, and that nothing makes garbage.
internal static class Use {
    internal static void Run() {
        foreach (bool checks in new[] { false, true }) {
            XChecks.Enabled = checks;
            Changes();
            Limits();
            RecordsWithPadding();
            Views();
            Disposed();
            States();
            WrongUse();
            Shared();
            Transactions();
            Deltas();
            Receiving();
            Asynchronous();
            LoopsThatGrow();
        }
        EndedElements();
        Readers();
        Handshake();
        Leaks();
        XChecks.Enabled = false;
        NoGarbage();
        Errors();
        Console.WriteLine("ok  changes, views, wrong use, sharing, transactions, deltas, receiving, handshake, no garbage");
    }
    const string Long = "text that takes a block of its own";

    static void Changes() {
        Test.Doing = "changes";
        using var buffer = new XBuffer<Kitchen>();
        Test.Require(buffer.MemoryBytes == 0, "a new buffer takes no memory");
        var k = buffer.Root;
        Test.Require(k.i32 == -5 && k.hero.marks[2] == 9 && k.mode == Mode.run && k.shot.mark.kind == 7, "the start of C++");
        Test.Require(Shot.Default.count == 1 && Shot.Default.mark.kind == 7, "Default");
        Test.Require(k.hero.power == 1.5 && k.pair[1].alive && k.item.count == 1, "the start of C++");

        // Fields, also those of a struct in a struct.
        k.i32 += 6;
        k.flag = true;
        k.pos.x = 2;
        k.shot.path[1].y += 3;
        k.shot.table[1][2] = 4;
        k.hero.marks[3]++;
        Interlocked.Increment(ref k.i64);
        Span<int> quad = k.quad;
        quad.Fill(3);
        foreach (ref Pos pos in (Span<Pos>)k.path) pos.x = 1;
        Test.Require(k.i32 == 1 && k.flag && k.pos.x == 2 && k.shot.path[1].y == 3 && k.shot.table[1][2] == 4, "fields");
        Test.Require(k.hero.marks[3] == 1 && k.i64 == 1 && k.quad[3] == 3 && k.path[1].x == 1, "fields");

        // Lists of values: by reference, as a Span, in a loop that adds to the list.
        k.scores.Resize(10);
        Span<int> scores = k.scores.Span;
        for (int i = 0; i < scores.Length; ++i) scores[i] = i;
        k.scores[3] += 100;
        k.scores[3] -= 100;
        int seen = 0;
        foreach (ref int x in k.scores) {
            if (seen++ < 5) k.scores.Add(x);
        }
        Test.Require(seen == 15, "a loop over a list that grows");
        Test.Require(k.scores.RemoveAll(x => x < 5) == 10 && k.scores[0] == 5 && k.scores.Count == 5, "RemoveAll");
        k.scores.AddRange(k.scores.Span);
        k.scores.InsertRange(1, k.scores.Span.Slice(0, 2));
        Test.Require(k.scores.Count == 12 && k.scores[1] == 5 && k.scores[2] == 6 && k.scores[11] == 9, "a part of the same list");
        k.scores.RemoveRange(0, 10);
        k.scores.Assign(k.scores.Span.Slice(1));
        Test.Require(k.scores.Count == 1 && k.scores[0] == 9, "Assign");
        k.shots.Add(Shot.Default);
        k.shots[0].rolls[1] = 8;
        foreach (ref Shot shot in k.shots) shot.count = 2;
        Test.Require(k.shots[0].rolls[1] == 8 && k.shots[0].count == 2, "an element that is a struct");
        k.triples.Resize(2);
        k.triples[1][2] = 7;
        Test.Require(k.triples[1][2] == 7 && k.triples[1].Length == 3, "an element that is an array");

        // Lists of views.
        k.lines.Add(Long);
        k.lines.Add("x");
        k.lines.Insert(1, k.lines[0].Utf8);
        k.lines[2].Append(k.lines[0].Utf8.Slice(4));
        Test.Require(k.lines[1].ToString() == Long && k.lines[2].ToString() == "x" + Long.Substring(4), "texts");
        int lengths = 0;
        foreach (var line in k.lines) {
            lengths += line.Length;
            if (k.lines.Count < 40) k.lines.Add("ten bytes!");
        }
        Test.Require(k.lines.Count == 40 && lengths == 2 * Long.Length + Long.Length - 3 + 37 * 10, "a loop over texts that grows");
        foreach (var line in k.lines) {
            if (k.lines.Count > 3) k.lines.RemoveRange(3, k.lines.Count - 3);
            ++lengths;
        }
        Test.Require(k.lines.Count == 3 && lengths == 3 * Long.Length - 3 + 370 + 3, "a loop over texts that shrinks");
        var item = k.items.Add();
        Test.Require(item.count == 1 && !item.price.HasValue, "the start of an element");
        item.price.Set(7);
        item.price.Value += 1;
        Test.Require(k.items[0].price.Value == 8 && k.items[0].price.GetValueOrDefault(1) == 8, "an optional");
        item.price.Reset();
        Test.Require(!item.price.TryGetValue(out int none) && none == 0 && item.price.GetValueOrDefault(1) == 1, "no value");
        k.tags[1].Set("tag");
        k.maybe_name.Emplace().Set("name");
        Test.Require(k.maybe_name.HasValue && k.maybe_name.Value.ToString() == "name" && k.tags[1].Length == 3, "texts");
        k.grid.Add().AddRange(stackalloc int[] { 1, 2, 3 });
        k.grid.Insert(0).Add(4);
        Test.Require(k.grid[1].Count == 3 && k.grid[0][0] == 4, "lists of lists");

        // Maps. Keys as C# strings, in the order of their bytes.
        k.quests.GetOrAdd(5) += 2;
        k.quests.GetOrAdd(5) += 2;
        k.quests[5] *= 3;
        k.quests.Set(1, 1);
        Test.Require(k.quests[5] == 12 && k.quests.Count == 2 && k.quests.KeyAt(0) == 1 && k.quests.ValueAt(1) == 12, "a map");
        foreach (var entry in k.quests) entry.Value += (int)entry.Key;
        Test.Require(k.quests[5] == 17 && k.quests[1] == 2, "values in a loop");
        k.cells.Set(new Cell { x = -1, y = 5 }, 1);
        k.cells.Set(new Cell { x = -2, y = 9 }, 2);
        Test.Require(k.cells.KeyAt(0).x == -2 && k.cells[new Cell { x = -1, y = 5 }] == 1, "a record as key");
        foreach (string key in new[] { "b", "h\u00e9llo", "a", Long, "" }) k.stats.Set(key, key.Length);
        k.by_name.GetOrAdd("m").id = 5;
        var keys = new List<string>();
        foreach (var (key, value) in k.stats) keys.Add(key.ToString() + value);
        Test.Require(string.Join(" ", keys) == "0 a1 b1 h\u00e9llo5 " + Long + Long.Length, "the order of the keys");
        Test.Require(k.stats["h\u00e9llo"] == 5 && k.stats.TryGetValue("b", out int one) && one == 1, "a key");
        Test.Require(k.by_name["m"].id == 5 && !k.by_name.ContainsKey("n") && k.stats.Remove("a") && !k.stats.Remove("a"), "a key");
        k.stats.RemoveAt(0);
        Test.Require(k.stats.KeyAt(0).ToString() == "b", "RemoveAt");

        // Other buffers.
        using var other = new XBuffer<Kitchen>();
        other.CopyFrom(buffer);
        Test.Require(other.Pack().SequenceEqual(buffer.Pack()) && other.Borrow().Length == other.SizeBytes, "a copy");
        other.Root.lines.Add().CopyFrom(buffer.Root.lines[0]);
        other.Root.hero.CopyFrom(buffer.Root.by_name["m"]);
        other.Root.title.Set(other.Root.lines[3].Utf8.Slice(5));
        other.Root.title.Append(other.Root.title.Utf8);
        Test.Require(other.Root.lines[3].ToString() == Long && other.Root.hero.id == 5, "a part of another buffer");
        Test.Require(other.Root.title.ToString() == Long.Substring(5) + Long.Substring(5), "a part of the same buffer");
        other.Clear();
        Test.Require(other.Root.i32 == -5 && other.Root.lines.Count == 0, "Clear");
        other.Reserve(10000);
        Test.Require(other.MemoryBytes >= 10000, "Reserve");
    }

    static void Limits() {
        Test.Doing = "limits";
        using var buffer = new XBuffer<Kitchen>(2000);
        buffer.Root.title.Set(new string('x', 3000));
        Test.Require(buffer.Root.title.Length == 3000, "the limit does not count before the message is sent");
        Test.Require(buffer.TryBorrow(out var image) == XError.OverLimit && image.Length > 3000, "the bytes are there all the same");
        Fails(XError.OverLimit, () => buffer.Borrow(), "Borrow");
        Fails(XError.OverLimit, () => buffer.Pack(), "Pack");
        var room = new byte[buffer.PackRoom];
        Test.Require(buffer.TryPack(room, out int bytes) == XError.OverLimit && bytes > 3000, "TryPack");
        using var other = new XBuffer<Kitchen>();
        Test.Require(new XReceiver(XLink.Untrusted, 10000).Load(other, room.AsSpan(0, bytes)) == XError.Ok, "it is a message");
        buffer.SetLimit(bytes);
        Test.Require(buffer.Pack().Length == bytes, "a limit that is just large enough");
        buffer.SetLimit(2000);
        buffer.Root.title.Clear();
        Test.Require(buffer.Borrow().Length <= 2000, "within the limit again");
        Test.Require(buffer.TryPack(room.AsSpan(0, 10), out int needed) == XError.NoSpace && needed == buffer.Pack().Length, "no room");

        // A program that only packs.
        for (int i = 0; i < 5000; ++i) {
            buffer.Root.lines.Add(Long);
            buffer.Root.lines.RemoveAt(0);
            buffer.Root.heroes.Add().bag.Resize(1 + i % 40);
            buffer.Root.heroes.Clear();
            buffer.Tidy();
        }
        Test.Require(buffer.SizeBytes < 20000, "Tidy");
    }

    // Views, though C++ has no containers in them.
    static void RecordsWithPadding() {
        Test.Doing = "records with padding";
        using var buffer = new XBuffer<Report>();
        var loose = buffer.Root.loose.Add();
        Test.Require(loose.count == 3, "the start of C++");
        loose.kind = 200;
        loose.count += 2;
        buffer.Root.by_id.GetOrAdd(9).CopyFrom(loose);
        buffer.Root.marks.Add(new Mark { kind = 1 });
        using var other = new XBuffer<Report>();
        Test.Require(new XReceiver(XLink.Untrusted, 1000).Load(other, buffer.Pack()) == XError.Ok, "a message");
        Test.Require(other.Root.by_id[9].count == 5 && other.Root.loose[0].kind == 200 && other.Root.marks[0].kind == 1, "its content");
    }

    static void Fails(XError error, Action action, string what) {
        try {
            action();
        } catch (XBufferException e) {
            Test.Require(e.Error == error, what + ": " + e.Error);
            return;
        }
        Test.Require(false, "no XBufferException: " + what);
    }
    static void Ends(Action action, string what) => Test.Throws<InvalidOperationException>(action, what);

    // Rule 1: a call for the whole message ends every view, also if nothing had to move.
    static void Views() {
        Test.Doing = "views";
        using var buffer = new XBuffer<Kitchen>();
        using var other = new XBuffer<Kitchen>();
        var receiver = new XReceiver(XLink.Trusted, 100000);
        var message = other.Pack().ToArray();
        buffer.Root.heroes.Add().name.Set(Long);

        var root = buffer.Root;
        var name = root.heroes[0].name;
        root.i32 = 3;
        root.lines.Add(Long);
        _ = buffer.Pack();
        _ = buffer.SizeBytes + buffer.PackRoom;
        Test.Require(name.ToString() == Long && root.i32 == 3, "changes and Pack end no view");

        foreach (var (what, call) in new (string, Action)[] {
            ("Borrow", () => buffer.Borrow()), ("Tidy", buffer.Tidy), ("Reserve", () => buffer.Reserve(1)),
            ("CopyFrom", () => buffer.CopyFrom(other)), ("Clear", buffer.Clear),
            ("Load", () => Test.Require(receiver.Load(buffer, message) == XError.Ok, "a message")),
            ("Prepare", () => receiver.Prepare(buffer, message.Length, out _)),
        }) {
            root = buffer.Root;
            var title = root.title;
            var scores = root.scores;
            call();
            Ends(() => _ = root.i32, "a view from before " + what);
            Ends(() => root.i32 = 1, "a change through a view from before " + what);
            Ends(() => scores.Add(1), "a change through a view from before " + what);
            Ends(() => _ = title.Utf8.Length, "a view from before " + what);
        }
        root = buffer.Root;
        Test.Require(receiver.Load(buffer, new byte[100]) == XError.WrongType && root.i32 == -5, "a refused message ends no view");
    }

    static void Disposed() {
        Test.Doing = "a disposed buffer";
        var buffer = new XBuffer<Kitchen>();
        var root = buffer.Root;
        var memory = buffer.BorrowMemory();
        buffer.Dispose();
        buffer.Dispose();
        Ends(() => _ = root.i32, "a view");
        Ends(() => _ = memory.Span.Length, "its memory");
        Test.Throws<ObjectDisposedException>(() => _ = buffer.Root, "Root");
        Test.Throws<ObjectDisposedException>(() => buffer.Borrow(), "Borrow");
        Test.Throws<ObjectDisposedException>(() => buffer.Pack(), "Pack");
        Test.Throws<ObjectDisposedException>(() => _ = buffer.Address, "Address");
        Test.Throws<ObjectDisposedException>(() => new XReceiver(XLink.Trusted, 1000).Load(buffer, new byte[100]), "Load");
        using var next = new XBuffer<Kitchen>();    // it can have the control block of the other one
        next.Root.i32 = 1;
        Ends(() => _ = root.i32, "a view, after another buffer");
    }

    // Each call on a buffer that has never been used, on one that was cleared, that is there to be received into, and that belongs
    // to C++.
    static void States() {
        var trusted = new XReceiver(XLink.Trusted, 100000);
        foreach (string state in new[] { "new", "cleared", "prepared", "of C++" }) {
            foreach (string call in new[] { "Root", "Borrow", "Pack", "Tidy", "Clear", "Reserve", "CopyFrom", "as source", "Load", "Commit" }) {
                Test.Doing = call + " on a buffer that is " + state;
                using var peer = new Peer();
                using var buffer = state == "of C++" ? XBuffer<Kitchen>.Attach(peer.Address) : new XBuffer<Kitchen>();
                using var other = new XBuffer<Kitchen>();
                other.Root.i32 = 6;
                byte[] message = other.Pack().ToArray();
                if (state == "cleared") {
                    buffer.Root.lines.Add(Long);
                    buffer.Clear();
                } else if (state == "prepared") {
                    buffer.Root.lines.Add(Long);
                    Test.Require(trusted.Prepare(buffer, message.Length, out var room) == XError.Ok, "Prepare");
                    message.CopyTo(room);
                }
                int expected = -5;
                switch (call) {
                    case "Root": _ = buffer.Root; break;
                    case "Borrow": Test.Require(buffer.Borrow().Length == 32 + 680, "an empty message"); break;
                    case "Pack": Test.Require(buffer.Pack().Length == 32 + 680, "an empty message"); break;
                    case "Tidy": buffer.Tidy(); break;
                    case "Clear": buffer.Clear(); break;
                    case "Reserve": buffer.Reserve(5000); break;
                    case "CopyFrom": buffer.CopyFrom(other); expected = 6; break;
                    case "as source": other.CopyFrom(buffer); Test.Require(other.Root.i32 == -5, "its content"); break;
                    case "Load": Test.Require(trusted.Load(buffer, message) == XError.Ok, "a message"); expected = 6; break;
                    case "Commit": {
                        XError error = trusted.Commit(buffer, message.Length);
                        Test.Require(error == (state == "prepared" ? XError.Ok : XError.Damaged), "it is " + error);
                        if (state == "prepared") expected = 6;
                        break;
                    }
                }
                Test.Require(buffer.Root.i32 == expected && buffer.Root.lines.Count == 0, "the content");
                buffer.Root.i32 = 9;
                buffer.Root.lines.Add(Long);
                Test.Require(trusted.Load(other, buffer.Borrow()) == XError.Ok && other.Root.i32 == 9, "it goes on");
                Test.Require(other.Root.lines[0].ToString() == Long, "it goes on");
            }
        }
    }

    static void WrongUse() {
        Test.Doing = "wrong use";
        using var buffer = new XBuffer<Kitchen>();
        var k = buffer.Root;
        k.scores.Add(1);
        k.lines.Add();
        k.quests.Set(3, 4);
        Outside(() => _ = k.scores[1], "an index");
        Outside(() => _ = k.scores[-1], "an index");
        Outside(() => k.scores[1] = 1, "an index");
        Outside(() => k.scores.Insert(2, 1), "an index");
        Outside(() => k.scores.RemoveAt(1), "an index");
        Outside(() => k.scores.RemoveRange(0, 2), "an index");
        Outside(() => k.scores.RemoveRange(-1, 1), "an index");
        Outside(() => k.scores.Reserve(-1), "a number of elements");
        Outside(() => k.scores.Resize(-1), "a number of elements");
        Outside(() => _ = k.lines[1], "an index");
        Outside(() => k.lines.Insert(2, "x"), "an index");
        Outside(() => _ = k.tags[2], "an index");
        Outside(() => k.quests.RemoveAt(1), "an index");
        Outside(() => k.quests.KeyAt(1), "an index");
        Outside(() => _ = k.by_id.ValueAt(0), "an index");
        Outside(() => buffer.Reserve(-1), "a number of bytes");
        Outside(() => new XBuffer<Kitchen>(-1), "a limit");
        int four = 4;
        Test.Throws<IndexOutOfRangeException>(() => k.quad[four] = 0, "an index");
        Test.Throws<IndexOutOfRangeException>(() => _ = k.shot.rolls[-four], "an index");
        Ends(() => k.scores.RemoveAll(x => {
            k.scores.Add(1);
            return false;
        }), "RemoveAll with a function that changes the list");

        Test.Throws<KeyNotFoundException>(() => _ = k.quests[4], "a key");
        Test.Throws<KeyNotFoundException>(() => k.quests[4] = 1, "a key");
        Test.Throws<KeyNotFoundException>(() => _ = k.stats["none"], "a key");
        Test.Require(!k.by_id.TryGetValue(1, out var nobody), "a key");
        Ends(() => _ = nobody.id, "the view of nothing");
        Ends(() => nobody.name.Set("x"), "the view of nothing");
        Test.Require(!k.maybe_hero.TryGetValue(out nobody), "an empty optional");
        Ends(() => _ = nobody.id, "the view of nothing");
        Ends(() => _ = k.maybe.Value, "no value");
        Ends(() => _ = k.maybe_hero.Value, "no value");
        Test.Throws<ArgumentNullException>(() => k.title.Set((string)null), "no string");
        Test.Require(k.scores.Count == 2 && k.quests.Count == 1, "nothing changed");
    }
    static void Outside(Action action, string what) => Test.Throws<ArgumentOutOfRangeException>(action, what);

    static void Shared() {
        Test.Doing = "one message with C++";
        // C++ has made it.
        var peer = new Peer();
        var mine = XBuffer<Kitchen>.Attach(peer.Address);
        var second = XBuffer<Kitchen>.Attach(peer.Address);
        mine.Root.lines.Add(Long);
        peer.Make(new[] { new Change { op = 32, length = 3 }, new Change { op = 0, v = 11 } }, "abc"u8);
        var k = mine.Root;
        Test.Require(k.lines.Count == 2 && k.lines[1].ToString() == "abc" && k.i32 == 11, "what C++ has changed");
        peer.Make(new[] { new Change { op = 14, v = 5 } }, default);
        Test.Require(k.scores[0] == 5 && second.Root.scores[0] == 5, "a change of C++ ends no view that it does not have to");
        Test.Require(Ops.Digest(k) == peer.Digest, "C++ reads the same");
        _ = peer.Borrow();
        Ends(() => _ = k.i32, "a call for the whole message in C++");
        second.Dispose();
        k = mine.Root;
        k.i32 = 12;
        byte[] theirs = peer.Borrow().ToArray();
        Test.Require(mine.Borrow().SequenceEqual(theirs), "one message");
        k = mine.Root;
        peer.Dispose();
        Ends(() => _ = k.i32, "a view after C++ has given the message back");
        Test.Throws<ObjectDisposedException>(() => _ = mine.Root, "a buffer after C++ has given the message back");
        Test.Throws<ObjectDisposedException>(() => mine.Borrow(), "a buffer after C++ has given the message back");
        mine.Dispose();

        // C# has made it, and C# or C++ gets its address.
        var owner = new XBuffer<Kitchen>();
        var attached = XBuffer<Kitchen>.Attach(owner.Address);
        using var cpp = Peer.From(owner.Address);
        cpp.Make(new[] { new Change { op = 13, v = 4, length = 2 } }, "Al"u8);
        Test.Require(owner.Root.hero.name.ToString() == "Al" && attached.Root.hero.id == 4, "what C++ has changed");
        attached.Dispose();
        Test.Require(owner.Root.hero.id == 4, "only the attached object has ended");
        attached = XBuffer<Kitchen>.Attach(owner.Address);
        nint address = owner.Address;
        owner.Dispose();
        Test.Throws<ObjectDisposedException>(() => _ = attached.Root, "after the owner was disposed");
        Test.Require(Peer.From(address) == null, "C++ does not take it either");
        attached.Dispose();

        using var tick = new XBuffer<Tick>();
        Fails(XError.WrongType, () => XBuffer<Kitchen>.Attach(tick.Address), "another message");
        Test.Require(Peer.From(tick.Address) == null, "another message in C++");
        Test.Throws<ArgumentNullException>(() => XBuffer<Kitchen>.Attach(0), "no address");
    }

    static void Transactions() {
        Test.Doing = "transactions";
        using var buffer = new XBuffer<Kitchen>(20000);
        Test.Require(!buffer.Transact(static k => { k.i32 = 1; return false; }) && buffer.Root.i32 == -5, "undone in an empty buffer");
        var root = buffer.Root;
        root.title.Set(Long);
        for (int i = 0; i < 50; ++i) root.heroes.Add().id = (uint)i;
        root.scores.Resize(100);
        byte[] before = buffer.Pack().ToArray();
        root = buffer.Root;
        ReadOnlySpan<byte> few = stackalloc byte[] { (byte)'h', (byte)'i' };
        bool isKept = buffer.Transact(few, static (k, text) => {
            k.title.Set(text);
            k.heroes[49].power = 3;
            return true;
        });
        Test.Require(isKept, "Transact");
        Ends(() => _ = root.i32, "a view from before");
        root = buffer.Root;
        Test.Require(root.title.ToString() == "hi" && root.heroes[49].power == 3, "what is kept");
        byte[] after = buffer.Pack().ToArray();

        // Every way to write: a field, a `ref`, a Span, in a loop, through a view that was taken before.
        Func<Kitchen, bool> change = k => {
            var heroes = k.heroes;
            ChangeText(heroes[30]);
            foreach (ref int x in k.scores.Span) x = 7;
            ref long i64 = ref k.i64;
            i64 = 9;
            k.title.Set(Long);
            heroes.RemoveAt(3);
            heroes.Insert(7).id = 5;
            k.stats.GetOrAdd("a key") = 4;
            k.pair[1].name.Set("a name that takes a block");
            foreach (var hero in heroes) hero.alive = !hero.alive;
            return false;
        };
        Test.Require(!buffer.Transact(change) && Same(buffer, after), "a transaction that is refused");
        Test.Require(buffer.TryTransact(change) == XError.Refused && Same(buffer, after), "TryTransact");
        Kitchen kept = default;
        Test.Throws<NotSupportedException>(() => buffer.Transact(k => {
            kept = k;
            change(k);
            throw new NotSupportedException();
        }), "what the function throws");
        Test.Require(Same(buffer, after), "a function that throws");
        Ends(() => _ = kept.i32, "a view from inside");

        // Over the limit; and calls that are not possible inside.
        Fails(XError.OverLimit, () => buffer.Transact(static k => { k.scores.Resize(10000); return true; }), "the limit");
        Test.Require(Same(buffer, after), "a transaction over the limit");
        using var other = new XBuffer<Kitchen>();
        Test.Require(buffer.Transact(k => {
            Test.Require(buffer.TryTransact(static _ => true) == XError.Busy, "a transaction inside another one");
            Fails(XError.Busy, () => buffer.Borrow(), "Borrow inside");
            Fails(XError.Busy, () => buffer.Clear(), "Clear inside");
            Fails(XError.Busy, () => buffer.Dispose(), "Dispose inside");
            Fails(XError.Busy, () => buffer.CopyFrom(other), "CopyFrom inside");
            Test.Require(new XReceiver(XLink.Untrusted, 1 << 20).Load(buffer, before) == XError.Busy, "Load inside");
            Fails(XError.Busy, () => other.CopyFrom(buffer), "a copy of what is not decided yet");
            Fails(XError.Busy, () => buffer.Pack(), "Pack inside");
            Test.Require(!other.Transact(o => { o.i32 = 8; k.i32 = 6; return false; }), "a transaction of another buffer");
            buffer.Root.u32 = 3;
            return k.i32 == 6 && other.Root.i32 == -5;
        }), "calls inside");
        Test.Require(buffer.Root.i32 == 6 && buffer.Root.u32 == 3, "changes between the calls");

        // C++ is called inside, and changes the same message.
        using var cpp = Peer.From(buffer.Address);
        ReadOnlySpan<Change> add = stackalloc Change[] { new Change { op = 0, v = 77 }, new Change { op = 41, v = 9 } };
        after = buffer.Pack().ToArray();
        foreach (bool keep in new[] { false, true }) {
            var result = buffer.TryTransact(add, (k, changes) => {
                k.i32 = 1;
                cpp.Make(changes, default);
                Test.Require(k.i32 == 77 && k.heroes[^1].id == 9, "what C++ has changed");
                k.heroes[^1].id = 10;
                return keep;
            });
            Test.Require(result == (keep ? XError.Ok : XError.Refused) && Same(buffer, after) != keep, "C++ inside");
        }
        Test.Require(cpp.Begin() == XError.Ok && buffer.TryTransact(static _ => true) == XError.Busy, "inside a transaction of C++");
        buffer.Root.i32 = 5;
        Test.Require(cpp.End(false) == XError.Refused && buffer.Root.i32 == 77, "C++ undoes what C# has written");
        Test.Throws<ArgumentNullException>(() => buffer.Transact(null), "no function");
    }
    static void ChangeText(Hero hero) {
        hero.power += 1;
        hero.name.Append(" and more of it");
        hero.bag.Add().id = 3;
    }
    static bool Same(XBuffer<Kitchen> buffer, byte[] packed) => buffer.Pack().SequenceEqual(packed);

    static void Deltas() {
        Test.Doing = "deltas";
        const int Limit = 100000;
        using var source = new XBuffer<Kitchen>();
        var sender = new XDeltaSender<Kitchen>();
        using var target = new XBuffer<Kitchen>();
        var receiver = new XDeltaReceiver<Kitchen>();
        Fails(XError.NeedWhole, () => sender.Whole(), "Whole before Next");
        source.Root.title.Set(Long);
        var frame = sender.Next(source);
        Test.Require(frame.IsWhole && !frame.IsEmpty, "the first frame is whole");
        Test.Require(receiver.Apply(target, frame.Bytes, 100) == XError.OverLimit && target.Root.title.Length == 0, "the limit");
        Test.Require(receiver.Apply(target, frame.Bytes, Limit) == XError.Ok && target.Root.title.ToString() == Long, "a whole frame");

        source.Root.u32 = 77;
        var title = target.Root.title;
        frame = sender.Next(source);
        Test.Require(!frame.IsWhole && !frame.IsEmpty && frame.Bytes.Length < 40, "a small change");
        var bytes = frame.Bytes.ToArray();
        Test.Require(receiver.Apply(target, bytes.AsSpan(0, bytes.Length - 1), Limit) == XError.Damaged && target.Root.u32 != 77, "a part");
        Test.Require(receiver.Apply(target, bytes, Limit) == XError.Ok && target.Root.u32 == 77, "a small change");
        Ends(() => _ = title.Length, "a view of the receiver");
        Test.Require(sender.Next(source).IsEmpty, "nothing has changed");

        // A transaction of the sender, or one that is undone.
        Test.Require(sender.Transact(source, static k => { k.scores.Add(5); return true; }), "Transact");
        Test.Require(!sender.Transact(source, 7, static (k, i) => { k.i32 = i; k.scores.Clear(); return false; }), "Transact");
        Test.Require(receiver.Apply(target, sender.Next(source).Bytes, Limit) == XError.Ok && target.Root.scores[0] == 5, "transactions");
        Test.Require(target.Root.i32 == -5, "a transaction that was refused");
        Test.Require(sender.Transact(source, k => {
            Fails(XError.Busy, () => sender.Next(source), "Next inside a transaction");
            Fails(XError.Busy, () => sender.Dispose(), "Dispose inside a transaction");
            return true;
        }), "a transaction without a change");

        // Somebody joins.
        using var joined = new XBuffer<Kitchen>();
        var second = new XDeltaReceiver<Kitchen>();
        Test.Require(second.Apply(joined, sender.Whole().Bytes, Limit) == XError.Ok && joined.Root.scores[0] == 5, "Whole");
        source.Root.scores[0] = 6;
        bytes = sender.Next(source).Bytes.ToArray();
        Test.Require(receiver.Apply(target, bytes, Limit) == XError.Ok && second.Apply(joined, bytes, Limit) == XError.Ok, "two receivers");
        Test.Require(target.Root.scores[0] == 6 && joined.Root.scores[0] == 6, "what two receivers have");
        Test.Require(second.Apply(joined, bytes, Limit) == XError.NeedWhole, "a frame that came before");

        target.Clear();
        source.Root.u32 = 2;
        Test.Require(receiver.Apply(target, sender.Next(source).Bytes, Limit) == XError.NeedWhole, "a buffer that was changed in between");
        sender.Restart();
        frame = sender.Next(source);
        Test.Require(frame.IsWhole && receiver.Apply(target, frame.Bytes, Limit) == XError.Ok && target.Root.u32 == 2, "after Restart");

        // Over the limit: Next begins again, TryNext goes on.
        source.SetLimit(500);
        source.Root.scores.Resize(1000);
        Test.Require(sender.TryNext(source, out frame) == XError.OverLimit && !frame.IsWhole, "TryNext over the limit");
        Test.Require(receiver.Apply(target, frame.Bytes, Limit) == XError.Ok && target.Root.scores.Count == 1000, "what TryNext gives");
        Fails(XError.OverLimit, () => sender.Next(source), "Next over the limit");
        source.SetLimit(Limit);
        Test.Require(sender.Next(source).IsWhole, "Next after one over the limit");
        sender.Dispose();
        sender.Dispose();
        Test.Throws<ObjectDisposedException>(() => sender.Next(source), "a sender that is disposed");
    }

    // Rule 2, with checks: an element that is gone, or that its container has moved.
    // A large list that has a piece of memory for itself grows with its block: the handle stays, and all elements are elsewhere.
    static void LoopsThatGrow() {
        Test.Doing = "lists that grow in a loop";
        using var buffer = new XBuffer<Report>();
        var list = buffer.Root.loose;
        for (int i = 0; i < 9000; ++i) list.Add();
        uint step = 0;
        foreach (var one in list) {
            one.count = step++;
            if (step % 100 == 50) list.Reserve(list.Count * 2 + (int)step * 100);
            if (step % 100 != 0) continue;
            int more = 10000 + (int)step * 100;
            list.Resize(list.Count + more);
            list.RemoveRange(list.Count - more, more);
        }
        Test.Require(step == 9000 && list.Count == 9000, "each element once");
        for (int i = 0; i < 9000; ++i) Test.Require(list[i].count == i, "what the loop has written");
    }

    static void EndedElements() {
        Test.Doing = "elements that end";
        XChecks.Enabled = true;
        using var buffer = new XBuffer<Kitchen>();
        var k = buffer.Root;
        k.heroes.Reserve(30);
        for (uint i = 0; i < 20; ++i) k.heroes.Add().id = i;
        var third = k.heroes[3];
        var tenth = k.heroes[10];
        var heroes = k.heroes;
        k.heroes.RemoveAt(10);
        Test.Require(third.id == 3 && heroes.Count == 19, "an element in front of it, and the list itself");
        Ends(() => _ = tenth.id, "a removed element");
        third.name.Set(Long);
        Test.Require(k.i32 == -5 && third.name.ToString() == Long, "a string that grows moves nothing");
        var name = third.name;
        k.heroes.Add().id = 5;
        Test.Require(third.id == 3, "a new one behind it");
        k.heroes.Insert(0);
        Ends(() => _ = third.id, "an element that has moved");
        Ends(() => name.Set("x"), "a field of an element that has moved");
        third = k.heroes[4];
        Test.Require(third.name.ToString() == Long, "taken again");
        k.heroes.Reserve(1000);
        Ends(() => _ = third.id, "a list that moved into a larger block");
        third = k.heroes[4];
        k.heroes.Clear();
        Ends(() => _ = third.id, "an element of a cleared list");

        // Lists in lists: what lies below goes as well.
        var row = k.grid.Add();
        row.Add(1);
        Test.Require(row.Count == 1, "the list that was added to");
        k.grid.RemoveAt(0);
        Ends(() => row.Add(2), "a removed list");
        var held = k.maybe_hero.Emplace();
        held.id = 5;
        k.maybe_hero.Reset();
        Ends(() => held.name.Set("x"), "a field of an optional that has no value any more");

        // Values that stay end when their own key goes or the map has to grow.
        k.by_id.Reserve(20);
        for (uint i = 0; i < 8; ++i) k.by_id.GetOrAdd(i * 2).id = i;
        var entry = k.by_id[8];
        k.by_id.GetOrAdd(1);
        k.by_id.Remove(2);
        Test.Require(k.by_id.GetOrAdd(8).id == 4 && entry.id == 4, "a value beside new ones and one that has gone");
        k.by_id.Remove(8);
        Ends(() => _ = entry.id, "a value that has gone");
        entry = k.by_id[10];
        k.by_id.Reserve(1000);
        Ends(() => _ = entry.id, "a value of a map that has grown");
        // Small ones move with every key.
        for (short i = 0; i < 4; ++i) k.groups.GetOrAdd(i).Add(i);
        var group = k.groups[2];
        k.groups.GetOrAdd(-1);
        Ends(() => _ = group.Count, "a small value beside a new key");

        // Also when C++ does it.
        using var cpp = Peer.From(buffer.Address);
        k.lines.Add("a");
        k.lines.Add("b");
        var line = k.lines[1];
        cpp.Make(new[] { new Change { op = 35, i = 0 } }, default);
        Ends(() => _ = line.Length, "an element that C++ has removed");
        Test.Require(k.lines[0].ToString() == "b" && k.i32 == -5, "the other views");
    }

    // While nobody changes it, any number of threads read a message, C# through Root as well.
    static void Readers() {
        foreach (bool checks in new[] { false, true }) {
            Test.Doing = "threads that read";
            XChecks.Enabled = checks;
            using var buffer = new XBuffer<Kitchen>();
            for (int i = 0; i < 200; ++i) {
                buffer.Root.lines.Add(Long + i);
                buffer.Root.stats.Set("key" + i, i);
            }
            _ = buffer.Borrow();
            ulong expected = Ops.Digest(buffer.Root);
            _ = buffer.Borrow();
            int wrong = 0;
            var threads = new Thread[4];
            for (int n = 0; n < threads.Length; ++n) {
                (threads[n] = new Thread(() => {
                    for (int i = 0; i < 200; ++i) {
                        if (Ops.Digest(buffer.Root) != expected || buffer.Root.stats["key77"] != 77) Interlocked.Increment(ref wrong);
                    }
                })).Start();
            }
            foreach (var thread in threads) thread.Join();
            Test.Require(wrong == 0, "what they read");
        }
    }

    static void Receiving() {
        Test.Doing = "receiving";
        using var source = new XBuffer<Kitchen>();
        source.Root.title.Set("h\u00e9llo, \u4e16");
        source.Root.scores.Add(1);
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
        Test.Require(untrusted.Commit(buffer, message.Length) == XError.Damaged, "a second Commit");
        Test.Require(untrusted.Prepare(buffer, 1 << 20, out room) == XError.OverLimit && room.Length == 0, "the limit of the receiver");

        // A frame of the size that the sender said, of which less has come; and one that is refused goes nowhere.
        using var target = new XBuffer<Kitchen>();
        target.Root.i32 = 8;
        Test.Require(untrusted.Prepare(buffer, message.Length + 100, out room) == XError.Ok, "room");
        message.CopyTo(room);
        room[32 + 48] = 7;
        Test.Require(untrusted.Commit(buffer, target, message.Length) == XError.Damaged && target.Root.i32 == 8, "a damaged one");
        room[32 + 48] = 0;
        Test.Require(untrusted.Commit(buffer, target, message.Length) == XError.Ok && target.Root.scores.Count == 1, "the repaired one");
    }

    // Memory for calls that take no Span.
    static void Asynchronous() {
        Test.Doing = "memory";
        using var source = new XBuffer<Kitchen>();
        source.Root.lines.Add(Long);
        ReadOnlyMemory<byte> sent = source.BorrowMemory();
        var receiver = new XReceiver(XLink.Trusted, 100000);
        using var buffer = new XBuffer<Kitchen>();
        Test.Require(receiver.PrepareMemory(buffer, sent.Length, out Memory<byte> room) == XError.Ok, "room");
        sent.CopyTo(room);
        using (var pinned = room.Pin()) Test.Require(!pinned.Equals(default), "it can be pinned");
        Test.Require(receiver.Commit(buffer, sent.Length) == XError.Ok && buffer.Root.lines[0].ToString() == Long, "a message");
        Ends(() => _ = room.Span.Length, "after Commit");
        _ = source.Borrow();
        Ends(() => _ = sent.Span.Length, "after the next Borrow");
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
        Ops.Make(source, changes, texts);
        var message = source.Pack().ToArray();
        using var buffer = new XBuffer<Kitchen>();
        var receiver = new XReceiver(XLink.Untrusted, 1 << 20);
        using var sender = new XDeltaSender<Kitchen>();
        using var follower = new XBuffer<Kitchen>();
        var follows = new XDeltaReceiver<Kitchen>();
        long total = 0;
        for (int round = 0; round < 3; ++round) {   // the first ones make types and compile
            long start = GC.GetAllocatedBytesForCurrentThread();
            for (int n = 0; n < 20; ++n) {
                Test.Require(receiver.PrepareMemory(buffer, message.Length, out var room) == XError.Ok, "room");
                message.CopyTo(room);
                Test.Require(receiver.Commit(buffer, message.Length) == XError.Ok, "a message");
                Ops.Digest(buffer.Root);
                Ops.Make(buffer, changes, texts);
                Test.Require(buffer.Root.stats.ContainsKey("a key") || buffer.Root.stats.GetOrAdd("a key") == 0, "a C# string as key");
                sender.Transact(buffer, texts.AsSpan(), static (k, text) => { k.title.Set(text); return true; });
                Test.Require(follows.Apply(follower, sender.Next(buffer).Bytes, 1 << 20) == XError.Ok, "a delta");
                total += buffer.BorrowMemory().Length + buffer.Pack().Length;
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
        Test.Require(named == Enum.GetValues(typeof(XError)).Length - 2, "the names");
    }
}
