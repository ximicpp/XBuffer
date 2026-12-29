using System;
using System.Threading;
using Game;
using XBufferNet;

// One buffer in the same memory for C++ and C# (docs/CSHARP.md, "Share a buffer with C++"). csharp/tests/native/test_share.cpp has
// more of this, without .NET.
internal static class Shared {
    // The same random changes to two buffers: to the shared one by C++ or by C#, in turn and inside each other, and to another one
    // by C++ alone.
    internal static void Run(int seeds, int steps) {
        long changes = 0;
        Differential.InParallel(seeds, seed => Interlocked.Add(ref changes, new Play(seed).Run(steps)));
        Console.WriteLine("ok  " + changes + " changes of one buffer, by C++ and C# in turn and inside each other");
    }

    sealed class Play {
        readonly Random r;
        readonly int seed;
        SharedPeer cpp;
        XBuffer<Kitchen> mine;
        Peer alone;
        long changes;
        internal Play(int seed) {
            r = new Random(seed);
            this.seed = seed;
        }

        internal long Run(int steps) {
            using (cpp = new SharedPeer())
            using (mine = XBuffer<Kitchen>.Attach(cpp.Handle))
            using (alone = new Peer())
            using (var follower = new XBuffer<Kitchen>())
            using (var other = new XBuffer<Kitchen>())
            using (var sender = new XDeltaSender<Kitchen>()) {
                var fromCpp = new XDeltaReceiver<Kitchen>();
                var fromMine = new XDeltaReceiver<Kitchen>();
                for (int step = 0; step < steps; ++step) {
                    Test.Doing = "shared, seed " + seed + ", step " + step;
                    Step(0);
                    Look();
                    if (step % 5 != 0) continue;
                    // Each side sends what both have changed.
                    ulong digest = alone.Digest;
                    Test.Require(fromCpp.Apply(follower, cpp.Next(), 1 << 26) == XError.Ok, "a delta of C++");
                    Test.Require(Ops.Digest(follower.Root) == digest, "what the delta of C++ brought");
                    Test.Require(fromMine.Apply(other, sender.Next(mine).Bytes, 1 << 26) == XError.Ok, "a delta of C#");
                    Test.Require(Ops.Digest(other.Root) == digest, "what the delta of C# brought");
                    Test.Require(mine.Pack().SequenceEqual(cpp.Pack()), "the message");
                    if (step % 50 == 0) {
                        var message = cpp.Pack().ToArray();
                        Test.Require(cpp.Load(message) == XError.Ok && alone.Load(XLink.Untrusted, message) == XError.Ok, "a message");
                        Look();
                    }
                }
            }
            return changes;
        }

        void Step(int depth) {
            var batch = new Differential.Batch(r);
            batch.Next();
            changes += batch.count;
            bool nested = depth < 3 && r.Next(3) == 0;
            if (r.Next(2) == 0) {
                // The other buffer gets its changes in the same order: here the inner ones come in the middle.
                Test.Require(batch.Edit(cpp, nested ? () => {
                    batch.Edit(alone, 0, batch.count / 2);
                    Inside(depth);
                } : null) == XError.Ok, "a change of C++");
                batch.Edit(alone, nested ? batch.count / 2 : 0, batch.count);
            } else {
                Test.Require(mine.Edit(k => {
                    batch.Edit(mine);
                    batch.Edit(alone, 0, batch.count);
                    if (nested) Inside(depth);
                }) == XError.Ok, "a change of C#");
            }
        }
        void Inside(int depth) {
            Look();
            Test.Throws<XBufferException>(() => mine.Borrow(), "Borrow inside a change");
            for (int n = r.Next(1, 4); n != 0; --n) Step(depth + 1);
            Look();
        }
        void Look() {
            ulong digest = alone.Digest;
            Test.Require(cpp.Digest == digest, "C++ reads something else");
            Test.Require(Ops.Digest(mine.Root) == digest, "C# reads something else");
        }
    }

    // ---- when a view is valid, and wrong use

    internal static void Rules() {
        foreach (bool checks in new[] { false, true }) {
            bool before = XChecks.Enabled;
            XChecks.Enabled = checks;
            Views();
            Ends();
            XChecks.Enabled = before;
        }
        NoGarbage();
        Console.WriteLine("ok  a buffer of C++: views, wrong use, no garbage");
    }

    static void Views() {
        Test.Doing = "views of a shared buffer";
        using var cpp = new SharedPeer();
        using var mine = XBuffer<Kitchen>.Attach(cpp.Handle);
        cpp.Add(5);     // to -5
        Test.Require(mine.Root.i32 == 0 && mine.Edit(k => k.i32 = 1) == XError.Ok, "after C++");

        var root = mine.Root;
        _ = cpp.Digest;
        Test.Require(root.i32 == 1, "C++ has only read");
        cpp.Add(1);
        Test.Throws<InvalidOperationException>(() => _ = root.i32, "a view from before a change of C++");

        // Inside an Edit the views stay, whatever C++ does with values.
        Test.Require(mine.Edit(k => {
            k.lines.Add().Set("a line");
            var line = k.lines[0];
            cpp.Add(1);
            Test.Require(k.i32 == 3 && line.ToString() == "a line", "a change of C++ inside an Edit");
            k.i32 += 1;
            Test.Throws<XBufferException>(() => mine.Clear(), "Clear inside an Edit");
        }) == XError.Ok, "an Edit");

        // In the middle of a change of C++.
        root = mine.Root;
        Kitchen inside = default;
        cpp.Edit(default, default, () => {
            Test.Throws<InvalidOperationException>(() => _ = root.i32, "a view from before it");
            inside = mine.Root;
            Test.Require(inside.i32 == 4 && inside.lines.Count == 1, "reading inside it");
            Test.Throws<XBufferException>(() => mine.Pack(), "Pack inside it");
            Test.Require(!mine.TryPackInside(), "TryPack inside it");
            Test.Throws<XBufferException>(() => mine.Clear(), "Clear inside it");
            Test.Require(mine.Edit(k => k.i32 = 10) == XError.Ok && mine.Root.i32 == 10, "an Edit inside it");
        });
        Test.Throws<InvalidOperationException>(() => _ = inside.i32, "a view from inside it");
        Test.Require(mine.Root.i32 == 10 && mine.Pack().Length != 0, "after it");
    }
    static bool TryPackInside(this XBuffer<Kitchen> buffer) {
        try {
            return buffer.TryPack(new byte[100000], out _);
        } catch (XBufferException e) when (e.Error == XError.Busy) {
            return false;
        }
    }

    static void Ends() {
        Test.Doing = "the end of a shared buffer";
        var cpp = new SharedPeer();
        var a = XBuffer<Kitchen>.Attach(cpp.Handle);
        var b = XBuffer<Kitchen>.Attach(cpp.Handle);
        a.Edit(k => k.i32 = 7);
        Test.Require(b.Root.i32 == 7, "attached twice");
        Test.Throws<XBufferException>(() => a.Edit(k => a.Dispose()), "Dispose inside an Edit");
        a.Dispose();
        a.Dispose();
        Test.Throws<ObjectDisposedException>(() => _ = a.Root, "disposed");
        cpp.Add(1);
        Test.Require(b.Root.i32 == 8, "the other one stays");
        b.Dispose();
        cpp.Add(1);
        using var c = XBuffer<Kitchen>.Attach(cpp.Handle);
        Test.Require(c.Root.i32 == 9, "the buffer stays with C++");

        try {
            XBuffer<WorldView>.Attach(cpp.Handle);
            Test.Require(false, "another message");
        } catch (XBufferException e) {
            Test.Require(e.Error == XError.WrongType && e.Message.Contains("WorldView"), e.Message);
        }
        Test.Throws<ArgumentNullException>(() => XBuffer<Kitchen>.Attach(IntPtr.Zero), "no handle");

        var root = c.Root;
        cpp.Dispose();
        Test.Throws<ObjectDisposedException>(() => _ = c.Root, "destroyed by C++");
        Test.Throws<ObjectDisposedException>(() => c.Edit(k => { }), "destroyed by C++");
        Test.Throws<InvalidOperationException>(() => _ = root.i32, "a view of a destroyed buffer");
    }

    static void NoGarbage() {
        Test.Doing = "no garbage with a shared buffer";
        using var cpp = new SharedPeer();
        using var mine = XBuffer<Kitchen>.Attach(cpp.Handle);
        long bytes = 0;
        for (int round = 0; round < 3; ++round) {
            long start = GC.GetAllocatedBytesForCurrentThread();
            for (int n = 0; n < 1000; ++n) {
                cpp.Add(1);
                mine.Edit(n, static (k, n) => k.i64 = n);
                Test.Require(mine.Root.i64 == n, "a value");
            }
            bytes = GC.GetAllocatedBytesForCurrentThread() - start;
        }
        Test.Require(bytes == 0, bytes + " bytes of garbage");
    }
}
