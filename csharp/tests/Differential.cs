using System;
using System.Collections.Concurrent;
using System.Threading;
using Game;
using XBufferNet;

// The same random changes in C++ and in C#: the same images, the same messages, the same content read, the same results at a
// limit. Messages and deltas change hands both ways.
internal static class Differential {
    // Random changes with their texts.
    internal sealed class Batch {
        readonly Random r;
        internal readonly Change[] changes = new Change[60];
        internal readonly byte[] texts = new byte[60 * 300];
        internal int count, bytes;
        internal Batch(Random r) { this.r = r; }

        internal void Next() {
            count = r.Next(8) == 0 ? r.Next(1, changes.Length) : r.Next(1, 8);
            bytes = 0;
            for (int n = 0; n < count; ++n) {
                int op = r.Next(Ops.Count);
                if ((op == 28 || op == 33 || op == 72) && r.Next(4) != 0) op = 41;     // what shortens lists, less often
                changes[n] = new Change { op = op, i = r.Next(1000), j = r.Next(24), v = r.Next(100000), length = Text() };
            }
        }
        // Lengths around the 10 bytes that fit into a head, and longer ones.
        int Text() {
            int length = r.Next(4) switch { 0 => r.Next(4), 1 => r.Next(8, 13), 2 => r.Next(40), _ => r.Next(300) };
            // Few different ones when short: keys come again.
            for (int i = 0; i < length; ++i) texts[bytes++] = (byte)('a' + r.Next(length < 4 ? 3 : 26));
            return length;
        }
        internal XError Edit(XBuffer<Kitchen> buffer) => Ops.Edit(buffer, changes, count, texts);
        internal XError Edit(Peer peer) => peer.Edit(changes.AsSpan(0, count), texts.AsSpan(0, bytes));
        // Those from `first` on, before `end`.
        internal XError Edit(Peer peer, int first, int end) {
            int from = 0, to = 0;
            for (int n = 0; n < end; ++n) {
                if (n == first) from = to;
                to += changes[n].length;
            }
            return peer.Edit(changes.AsSpan(first, end - first), texts.AsSpan(first < end ? from : to, first < end ? to - from : 0));
        }
        internal XError Edit(SharedPeer peer, Action between = null) =>
            peer.Edit(changes.AsSpan(0, count), texts.AsSpan(0, bytes), between);
    }

    static void Same(ReadOnlySpan<byte> mine, ReadOnlySpan<byte> cpp, string what) {
        if (mine.SequenceEqual(cpp)) return;
        int at = 0;
        while (at < mine.Length && at < cpp.Length && mine[at] == cpp[at]) ++at;
        Test.Require(false, what + " differs from byte " + at + " on; C# has " + mine.Length + " bytes, C++ " + cpp.Length);
    }

    internal static void Run(int seeds, int steps) {
        long changes = 0, refused = 0, bytes = 0;
        InParallel(seeds, seed => {
            var (c, o, b) = Seed(seed, steps);
            Interlocked.Add(ref changes, c);
            Interlocked.Add(ref refused, o);
            Interlocked.Add(ref bytes, b);
        });
        Test.Require(refused > seeds, "the limit was not reached");
        Console.WriteLine("ok  " + changes + " changes in C++ and C#, " + seeds * steps + " edits (" + refused + " over the limit), " +
                          bytes / seeds / steps + " bytes on average");
    }

    // Each seed in a thread of its own: where blocks lie depends on the memory that a thread keeps for its next edit.
    internal static void InParallel(int count, Action<int> work) {
        var failures = new ConcurrentQueue<Exception>();
        int next = -1;
        void Loop() {
            for (int i; failures.IsEmpty && (i = Interlocked.Increment(ref next)) < count;) {
                var thread = new Thread(() => {
                    try {
                        work(i);
                    } catch (Exception e) {
                        failures.Enqueue(e);
                    }
                }, 1 << 22);
                thread.Start();
                thread.Join();
            }
        }
        var loops = new Thread[Math.Max(1, Environment.ProcessorCount)];
        for (int i = 0; i < loops.Length; ++i) (loops[i] = new Thread(Loop)).Start();
        foreach (var loop in loops) loop.Join();
        if (failures.TryDequeue(out var first)) throw new Exception("seed failed", first);
    }

    static (long, long, long) Seed(int seed, int steps) {
        long changes = 0, refused = 0, bytes = 0;
        var r = new Random(seed);
        int limit = seed % 4 == 3 ? 6000 + 500 * (seed % 16) : int.MaxValue;
        using var cpp = new Peer(limit);
        using var mine = new XBuffer<Kitchen>(limit);
        using var sender = new XDeltaSender<Kitchen>();
        using var follower = new XBuffer<Kitchen>();
        var receiver = new XDeltaReceiver<Kitchen>();
        var batch = new Batch(r);
        for (int step = 0; step < steps; ++step) {
            batch.Next();
            Test.Doing = "seed " + seed + ", step " + step + ", first change " + batch.changes[0].op;
            XError a = batch.Edit(mine), b = batch.Edit(cpp);
            Test.Require(a == b, "C++ says " + b + ", C# " + a);
            changes += batch.count;
            if (a != XError.Ok) ++refused;

            Same(mine.Borrow(), cpp.Borrow(), "the image");
            if (step % 3 == 0) {
                // The same bytes but for the name of the stream, which is random; each side follows the other one.
                var fromMe = sender.Next(mine).Bytes;
                var fromPeer = cpp.Next();
                Same(fromMe.Slice(0, 4), fromPeer.Slice(0, 4), "the start of the delta");
                Same(fromMe.Slice(12), fromPeer.Slice(12), "the delta");
                Test.Require(cpp.Apply(fromMe) == XError.Ok, "C++ refuses the C# delta");
                Test.Require(receiver.Apply(follower, fromPeer, 1 << 26) == XError.Ok, "C# refuses the C++ delta");
                if (step % 4 == 0) {
                    ulong digest = Ops.Digest(mine.Root);
                    Test.Require(cpp.FollowerDigest == digest && Ops.Digest(follower.Root) == digest, "a delta made another content");
                }
            }
            if (step % 4 == 0) {
                var message = mine.Pack();
                bytes += 4 * message.Length;
                Same(message, cpp.Pack(), "the message");
                Test.Require(Ops.Digest(mine.Root) == cpp.Digest, "C# reads other values than C++");
            }
            if (step % 32 == 31) {
                // Both go on with what the other one sends.
                bool image = r.Next(3) == 0, inPlace = r.Next(2) == 0;
                XLink link = image || r.Next(2) == 0 ? XLink.Trusted : XLink.Untrusted;
                var loader = new XReceiver(link, 1 << 26);
                byte[] fromCpp = (image ? cpp.Borrow() : cpp.Pack()).ToArray(), fromMine = (image ? mine.Borrow() : mine.Pack()).ToArray();
                if (!inPlace) {
                    Test.Require(loader.Load(mine, fromCpp) == XError.Ok, "C# refuses the C++ message");
                } else {
                    using var memory = new XBuffer<Kitchen>();
                    Test.Require(loader.Prepare(memory, fromCpp.Length, out var room) == XError.Ok, "no room");
                    fromCpp.CopyTo(room);
                    Test.Require(loader.Commit(memory, mine, fromCpp.Length) == XError.Ok, "C# refuses the C++ message in place");
                }
                Test.Require(cpp.Load(link, fromMine, inPlace) == XError.Ok, "C++ refuses the C# message");
                Test.Require(Ops.Digest(mine.Root) == cpp.Digest, "the content changed on the way");
            }
        }
        return (changes, refused, bytes);
    }

    // Damaged messages: C# refuses what C++ refuses, for the same reason.
    internal static void RunDamaged(int rounds) {
        int refused = 0;
        InParallel(8, seed => {
            var r = new Random(1000 + seed);
            var receiver = new XReceiver(XLink.Untrusted, 1 << 26);
            using var cpp = new Peer();
            using var mine = new XBuffer<Kitchen>();
            using var source = new XBuffer<Kitchen>();
            var batch = new Batch(r);
            var bad = new byte[0];
            for (int round = 0; round < rounds / 8; ++round) {
                if (round % 100 == 0) {
                    batch.Next();
                    batch.Edit(source);
                }
                Test.Doing = "damaged message " + round + ", seed " + seed;
                var good = source.Pack();
                if (bad.Length < good.Length) bad = new byte[good.Length * 2];
                good.CopyTo(bad);
                ReadOnlySpan<byte> message = bad.AsSpan(0, Damage(r, bad.AsSpan(0, good.Length)));
                XError a = receiver.Load(mine, message), b = cpp.Load(XLink.Untrusted, message);
                Test.Require(a == b, "C++ says " + b + ", C# " + a);
                if (a != XError.Ok) Interlocked.Increment(ref refused);
                else if (round % 4 == 0) Test.Require(Ops.Digest(mine.Root) == cpp.Digest, "C# reads other values than C++");
            }
        });
        Test.Require(refused > rounds / 8 && refused < rounds, "the damage is too large or too small");
        Console.WriteLine("ok  " + rounds + " damaged messages, " + refused + " refused");
    }

    static int Damage(Random r, Span<byte> message) {
        for (int n = r.Next(1, 4); n != 0; --n) {
            int at = r.Next(message.Length);
            switch (r.Next(3)) {
                case 0: message[at] ^= (byte)(1 << r.Next(8)); break;
                case 1: message[at] = (byte)r.Next(256); break;
                default:    // a word a little larger or smaller
                    at &= ~3;
                    if (at + 4 <= message.Length)
                        BitConverter.TryWriteBytes(message.Slice(at), BitConverter.ToInt32(message.Slice(at)) + r.Next(-2, 3) * 4);
                    break;
            }
        }
        return r.Next(16) == 0 ? r.Next(message.Length) : message.Length;
    }
}
