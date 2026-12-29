using System;
using System.Collections.Concurrent;
using System.Threading;
using Game;
using XBufferNet;

// The same random changes in C++, in C#, and by both in turn on one message that they share, some of them in transactions, which
// are kept or not: the same images, the same messages and deltas, the same content read. Messages change hands both ways.
internal static class Differential {
    // Random changes with their texts.
    internal sealed class Batch {
        readonly Random r;
        internal readonly Change[] changes = new Change[60];
        internal readonly byte[] texts = new byte[60 * 300];
        internal int count, bytes;
        internal Batch(Random r) { this.r = r; }

        internal bool isTransaction, keep;

        internal void Next() {
            isTransaction = r.Next(3) == 0;
            keep = r.Next(4) != 0;
            count = r.Next(8) == 0 ? r.Next(1, changes.Length) : r.Next(1, 8);
            bytes = 0;
            for (int n = 0; n < count; ++n) {
                int op = r.Next(Ops.Count);
                if ((op == 28 || op == 33 || op == 79) && r.Next(4) != 0) op = 41;     // what shortens lists, less often
                if (op == 78 && isTransaction) op = 42;     // Tidy
                changes[n] = new Change { op = op, i = r.Next(1000), j = r.Next(24), v = r.Next(100000), length = Text() };
            }
        }
        // Lengths around the 7 bytes that fit into a handle, and longer ones.
        int Text() {
            int length = r.Next(4) switch { 0 => r.Next(4), 1 => r.Next(5, 13), 2 => r.Next(40), _ => r.Next(300) };
            // Few different ones when short: keys come again.
            for (int i = 0; i < length; ++i) texts[bytes++] = (byte)('a' + r.Next(length < 4 ? 3 : 26));
            return length;
        }
        internal void Make(XBuffer<Kitchen> buffer) => Ops.Make(buffer, changes.AsSpan(0, count), texts);
        internal void Make(Peer peer) => peer.Make(changes.AsSpan(0, count), texts.AsSpan(0, bytes));
        // Each change by one of the two, which work on the same message.
        internal void Make(XBuffer<Kitchen> mine, Peer cpp) {
            int text = 0;
            for (int n = 0; n < count; ++n) {
                var change = changes.AsSpan(n, 1);
                var itsText = texts.AsSpan(text, changes[n].length);
                if (r.Next(2) == 0) Ops.Make(mine, change, itsText);
                else cpp.Make(change, itsText);
                text += changes[n].length;
            }
        }
        // As a transaction, or not.
        internal XError Do(XDeltaSender<Kitchen> sender, XBuffer<Kitchen> buffer) {
            if (!isTransaction) {
                Make(buffer);
                return XError.Ok;
            }
            Func<Kitchen, (Batch, XBuffer<Kitchen>), bool> change = static (_, s) => {
                s.Item1.Make(s.Item2);
                return s.Item1.End();
            };
            try {
                return r.Next(2) == 0 ? sender.TryTransact(buffer, (this, buffer), change) : buffer.TryTransact((this, buffer), change);
            } catch (NotSupportedException) {
                return XError.Refused;
            }
        }
        internal XError Do(Peer peer) {
            if (isTransaction) Test.Require(peer.Begin() == XError.Ok, "a transaction of C++");
            Make(peer);
            return isTransaction ? peer.End(keep) : XError.Ok;
        }
        internal XError Do(XBuffer<Kitchen> mine, Peer cpp) {
            if (isTransaction && r.Next(2) == 0) {
                return mine.TryTransact((this, mine, cpp), static (_, s) => {
                    s.Item1.Make(s.Item2, s.Item3);
                    return s.Item1.keep;
                });
            }
            if (isTransaction) Test.Require(cpp.Begin() == XError.Ok, "a transaction of C++");
            Make(mine, cpp);
            return isTransaction ? cpp.End(keep) : XError.Ok;
        }
        bool End() => keep || r.Next(2) == 0 ? keep : throw new NotSupportedException();
    }

    static void Same(ReadOnlySpan<byte> mine, ReadOnlySpan<byte> cpp, string what) {
        if (mine.SequenceEqual(cpp)) return;
        int at = 0;
        while (at < mine.Length && at < cpp.Length && mine[at] == cpp[at]) ++at;
        Test.Require(false, what + " differs from byte " + at + " on; C# has " + mine.Length + " bytes, C++ " + cpp.Length);
    }

    internal static void Run(int seeds, int steps) {
        long changes = 0, refused = 0, kept = 0, bytes = 0;
        InParallel(seeds, seed => {
            var (c, o, k, b) = Seed(seed, steps);
            Interlocked.Add(ref changes, c);
            Interlocked.Add(ref refused, o);
            Interlocked.Add(ref kept, k);
            Interlocked.Add(ref bytes, b);
        });
        Test.Require(refused > seeds, "the limit was not reached");
        Console.WriteLine("ok  " + changes + " changes in C++, C# and both, " + seeds * steps + " rounds (" + refused +
                          " over the limit), " + kept + " transactions kept, " + bytes / seeds / steps + " bytes on average");
    }

    static void InParallel(int count, Action<int> work) {
        var failures = new ConcurrentQueue<Exception>();
        int next = -1;
        var threads = new Thread[Math.Max(1, Environment.ProcessorCount)];
        for (int n = 0; n < threads.Length; ++n) {
            (threads[n] = new Thread(() => {
                try {
                    for (int i; failures.IsEmpty && (i = Interlocked.Increment(ref next)) < count;) work(i);
                } catch (Exception e) {
                    failures.Enqueue(e);
                }
            }, 1 << 22)).Start();
        }
        foreach (var thread in threads) thread.Join();
        if (failures.TryDequeue(out var first)) throw new Exception("seed failed", first);
    }

    static (long, long, long, long) Seed(int seed, int steps) {
        long changes = 0, refused = 0, kept = 0, bytes = 0;
        var r = new Random(seed);
        int limit = seed % 4 == 3 ? 6000 + 500 * (seed % 16) : int.MaxValue;
        using var cpp = new Peer(limit);
        using var mine = new XBuffer<Kitchen>(limit);
        // The shared one belongs to C# or to C++.
        using var owner = seed % 2 == 0 ? new XBuffer<Kitchen>(limit) : null;
        using var cppShared = owner != null ? Peer.From(owner.Address) : new Peer(limit);
        using var attached = owner == null ? XBuffer<Kitchen>.Attach(cppShared.Address) : null;
        var shared = owner ?? attached;
        Peer.SameLedgers(mine.Address, cpp.Address, cppShared.Address);
        using var sender = new XDeltaSender<Kitchen>();
        using var sharedSender = new XDeltaSender<Kitchen>();
        using var follower = new XBuffer<Kitchen>();        // of the one in C++
        var receiver = new XDeltaReceiver<Kitchen>();
        var batch = new Batch(r);
        for (int step = 0; step < steps; ++step) {
            batch.Next();
            Test.Doing = "seed " + seed + ", step " + step + ", first change " + batch.changes[0].op;
            XError error = batch.Do(sender, mine), theirs = batch.Do(cpp);
            Test.Require(error == theirs, "the transaction: C++ says " + theirs + ", C# " + error);
            theirs = batch.Do(shared, cppShared);
            Test.Require(error == theirs, "the transaction of the shared one: " + theirs);
            changes += batch.count;
            if (batch.isTransaction && error == XError.Ok) ++kept;

            if (r.Next(2) == 0) {
                // The same bytes but for the name of the stream, which is random; each side follows the other one.
                error = sender.TryNext(mine, out var delta);
                var fromCpp = cpp.Next();
                Test.Require(error == cpp.Error, "the limit of the delta");
                Test.Require(sharedSender.TryNext(shared, out var other) == error, "the limit of the shared delta");
                Same(delta.Bytes.Slice(0, 4), fromCpp.Slice(0, 4), "the start of the delta");
                Same(delta.Bytes.Slice(12), fromCpp.Slice(12), "the delta");
                Same(other.Bytes.Slice(12), fromCpp.Slice(12), "the delta of the shared one");
                Test.Require(cpp.Apply(delta.Bytes) == XError.Ok, "C++ refuses the C# delta");
                Test.Require(receiver.Apply(follower, fromCpp, 1 << 26) == XError.Ok, "C# refuses the C++ delta");
                if (r.Next(4) == 0) {
                    ulong digest = cpp.Digest;
                    Test.Require(cpp.FollowerDigest == digest && Ops.Digest(follower.Root) == digest, "a delta made another content");
                }
            }
            error = mine.TryBorrow(out var image);
            Same(image, cpp.Borrow(), "the image");
            Test.Require(error == cpp.Error, "C++ says " + cpp.Error + ", C# " + error);
            if (error != XError.Ok) ++refused;
            bool byCpp = r.Next(2) == 0;
            Test.Require((byCpp ? cppShared.Error : shared.TryBorrow(out image)) == error || byCpp, "the limit of the shared one");
            Same(byCpp ? cppShared.Borrow() : image, cpp.Borrow(), "the shared image");
            if (step % 4 == 0) {
                ulong digest = Ops.Digest(mine.Root);
                Test.Require(digest == cpp.Digest, "C# reads other values than C++");
                Test.Require(digest == cppShared.Digest && digest == Ops.Digest(shared.Root), "other values in the shared one");
                var message = Pack(mine);
                bytes += 4 * message.Length;
                Same(message, cpp.Pack(), "the message");
                Same(message, byCpp ? cppShared.Pack() : Pack(shared), "the shared message");
            }
            if (step % 32 == 31) {
                // All go on with what another one sends.
                bool whole = r.Next(3) == 0, inPlace = r.Next(2) == 0;
                XLink link = whole || r.Next(2) == 0 ? XLink.Trusted : XLink.Untrusted;
                byte[] fromCpp = (whole ? cpp.Borrow() : cpp.Pack()).ToArray();
                byte[] fromMine = (whole ? mine.TryBorrow(out image) == XError.Refused ? default : image : Pack(mine)).ToArray();
                Load(mine, link, fromCpp, inPlace);
                Test.Require(cpp.Load(link, fromMine, inPlace) == XError.Ok, "C++ refuses the C# message");
                if (byCpp) Test.Require(cppShared.Load(link, fromMine, inPlace) == XError.Ok, "C++ refuses the C# message");
                else Load(shared, link, fromCpp, inPlace);
                Test.Require(Ops.Digest(mine.Root) == cpp.Digest, "the content changed on the way");
            }
        }
        return (changes, refused, kept, bytes);
    }
    // Also over the limit, where Pack throws.
    static ReadOnlySpan<byte> Pack(XBuffer<Kitchen> buffer) {
        var message = new byte[buffer.PackRoom];
        buffer.TryPack(message, out int bytes);
        return message.AsSpan(0, bytes);
    }
    static void Load(XBuffer<Kitchen> buffer, XLink link, byte[] message, bool inPlace) {
        var loader = new XReceiver(link, 1 << 26);
        if (!inPlace) {
            Test.Require(loader.Load(buffer, message) == XError.Ok, "C# refuses the C++ message");
            return;
        }
        using var memory = new XBuffer<Kitchen>();
        Test.Require(loader.Prepare(memory, message.Length, out var room) == XError.Ok, "no room");
        message.CopyTo(room);
        Test.Require(loader.Commit(memory, buffer, message.Length) == XError.Ok, "C# refuses the C++ message in place");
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
                    batch.Make(source);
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
