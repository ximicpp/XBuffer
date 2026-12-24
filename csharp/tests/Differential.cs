using System;
using Game;
using XBufferNet;

// The same random edits in C++ and in C#: the same bytes, the same content
// read, the same errors at a small maximum. Messages and deltas change hands
// both ways.
internal static class Differential {
    static readonly byte[] text = new byte[300];

    // Lengths around the 10 bytes that fit into a string's head, and longer ones.
    internal static ReadOnlySpan<byte> Text(Random r) {
        int length = r.Next(4) switch { 0 => r.Next(4), 1 => r.Next(8, 13), 2 => r.Next(40), _ => r.Next(300) };
        // Few different ones when short: keys come again.
        for (int i = 0; i < length; ++i) text[i] = (byte)('a' + r.Next(length < 4 ? 3 : 26));
        return text.AsSpan(0, length);
    }

    delegate ReadOnlySpan<byte> Send();
    // The bytes, or why there was no room to make them.
    static XError Sent(Send send, out byte[] bytes) {
        bytes = null;
        try {
            bytes = send().ToArray();
            return XError.Ok;
        } catch (XBufferException e) {
            return e.Error;
        }
    }

    // Both send the same bytes, or refuse for the same reason.
    static byte[] Same(Send mine, Send cpp, string what, int skip = 0) {
        XError wrongHere = Sent(mine, out var a), wrongThere = Sent(cpp, out var b);
        Test.Require(wrongHere == wrongThere, what + ": C++ says " + wrongThere + ", C# " + wrongHere);
        if (wrongHere != XError.Ok || a.AsSpan(Math.Min(skip, a.Length)).SequenceEqual(b.AsSpan(Math.Min(skip, b.Length)))) return a;
        int at = 0;
        while (at < a.Length && at < b.Length && (at < skip || a[at] == b[at])) ++at;
        Test.Require(false, what + ": the bytes differ from " + at + " on; C# has " + a.Length + ", C++ " + b.Length);
        return null;
    }

    internal static void Run(int seeds, int steps) {
        long edits = 0, refused = 0, deltas = 0, bytes = 0;
        for (int seed = 0; seed < seeds; ++seed) {
            var r = new Random(seed);
            // Some at a maximum they reach.
            int maximum = seed % 4 == 3 ? 12000 + 1000 * (seed % 16) : 1 << 26;
            using var cpp = new Peer(maximum);
            using var mine = XBuffer<Kitchen>.Create(maximum);
            // The receivers of the other side's deltas.
            using var cppReplica = new Peer();
            using var relay = new Peer();
            using var replica = new XBuffer<Kitchen>(XLink.FromServer);
            using var baseline = new XDeltaBaseline();
            var held = new Held();
            for (int step = 0; step < steps; ++step) {
                int op = r.Next(Ops.Count + 1), i = r.Next(1000), j = r.Next(24), v = r.Next(100000);
                if (op == 70 && r.Next(4) != 0) op = 41;    // clear less often
                Test.Doing = "seed " + seed + ", step " + step + ", edit " + op;
                var t = Text(r);
                XError b = cpp.Edit(op, i, j, v, t), a = Ops.Edit(mine, op, i, j, v, t);
                Test.Require(a == b, "C++ says " + b + ", C# " + a);
                ++edits;
                if (a != XError.Ok) ++refused;
                held.Edited(mine.Root, op, i, v, r);
                if (step % 8 == 7) Same(() => mine.Wire, () => cpp.Wire(), "after an edit");
                if (step % 64 == 63) Test.Require(Ops.Digest(mine.Root) == cpp.Digest, "C# reads other values than C++");
                if (step % 10 == 9) {
                    bool digest = r.Next(2) == 0;
                    // A baseline has a random number, bytes 4 to 11.
                    var delta = Same(() => mine.SaveDelta(baseline, digest), () => cpp.Delta(digest), "a delta", 12);
                    if (delta != null && delta.Length != 0) {
                        Test.Require(replica.ApplyDelta(delta) == XError.Ok, "C# refuses a delta");
                        Test.Require(cppReplica.Apply(delta) == XError.Ok, "C++ refuses a delta");
                        ++deltas;
                        bytes += delta.Length;
                    }
                    if (step % 200 == 199 && delta != null) {
                        Same(() => replica.Wire, () => cppReplica.Wire(), "the replicas");
                        Test.Require(cppReplica.Digest == cpp.Digest, "a replica in C++ differs");
                        Test.Require(replica.Verify() == XError.Ok, "a replica does not pass the full check");
                    }
                }
                if (step % 500 == 499) {
                    // Through a third buffer, and both go on with what that sends.
                    var sent = Same(() => mine.Wire, () => cpp.Wire(), "a message");
                    if (sent == null) continue;
                    Test.Require(relay.Load(sent) == XError.Ok, "C++ refuses the C# message");
                    var fromCpp = relay.Wire((Peer.Send)r.Next(3)).ToArray();
                    Test.Require(cpp.Load(fromCpp) == XError.Ok, "C++ refuses the C++ message");
                    if (r.Next(2) == 0) {
                        Test.Require(mine.Load(fromCpp) == XError.Ok, "C# refuses the C++ message");
                    } else {
                        fromCpp.CopyTo(mine.Prepare(fromCpp.Length));
                        Test.Require(!mine.HasRoot && mine.Commit(fromCpp.Length) == XError.Ok, "C# refuses the C++ message in place");
                    }
                    Test.Require(Ops.Digest(mine.Root) == cpp.Digest, "the content changed on the way");
                    held.Replaced(mine.Root);
                }
            }
        }
        Test.Require(refused > edits / 1000, "the small maximum was not reached");
        Console.WriteLine("ok  " + edits + " edits in C++ and C# (" + refused + " without room), " + deltas + " deltas, " +
                          bytes / deltas + " bytes on average");
    }

    // Damaged messages and deltas: C# refuses what C++ refuses, for the same reason.
    internal static void RunDamaged(int rounds) {
        var r = new Random(99);
        int refused = 0;
        using var cpp = new Peer();
        using var mine = new XBuffer<Kitchen>(XLink.FromClient);
        using var replica = Checked();
        for (int round = 0; round < rounds;) {
            using var source = new Peer();
            for (int step = 0; step < 200; ++step) source.Edit(r.Next(70), r.Next(1000), r.Next(24), r.Next(100000), Text(r));
            var wire = source.Wire((Peer.Send)(round / 2000 % 3)).ToArray();
            var key = source.Delta(false).ToArray();
            for (int step = 0; step < 10; ++step) source.Edit(r.Next(70), r.Next(1000), r.Next(24), r.Next(100000), Text(r));
            var delta = source.Delta(true).ToArray();
            for (int n = 0; n < 2000; ++n, ++round) {
                Test.Doing = "damaged message " + round;
                ReadOnlySpan<byte> bad = Damage(r, wire);
                XError a = mine.Load(bad), b = cpp.Load(bad);
                Test.Require(a == b && mine.HasRoot == (a == XError.Ok), "C++ says " + b + ", C# " + a);
                if (a != XError.Ok) ++refused;
                else if (n % 16 == 0) Test.Require(Ops.Digest(mine.Root) == cpp.Digest, "C# reads other values than C++");
                if (n % 4 != 0) continue;
                Test.Doing = "damaged delta " + round;
                Test.Require(replica.ApplyDelta(key) == cpp.Apply(key), "the key delta");
                bad = Damage(r, n % 8 == 0 ? key : delta);
                a = replica.ApplyDelta(bad);
                b = cpp.Apply(bad);
                Test.Require(a == b, "C++ says " + b + ", C# " + a);
            }
        }
        Test.Require(refused > rounds / 8 && refused < rounds, "the damage is too large or too small");
        Console.WriteLine("ok  " + rounds + " damaged messages, " + refused + " refused, and " + rounds / 4 + " damaged deltas");
    }

    // Deltas come from a server; a development build checks all of them.
    static XBuffer<Kitchen> Checked() {
        bool before = XChecks.Enabled;
        XChecks.Enabled = true;
        try {
            return new XBuffer<Kitchen>(XLink.FromServer);
        } finally {
            XChecks.Enabled = before;
        }
    }

    static byte[] damaged = new byte[0];
    static ReadOnlySpan<byte> Damage(Random r, byte[] good) {
        if (damaged.Length < good.Length) damaged = new byte[good.Length * 2];
        good.CopyTo(damaged, 0);
        for (int n = r.Next(1, 4); n != 0; --n) {
            int at = r.Next(good.Length);
            switch (r.Next(3)) {
                case 0: damaged[at] ^= (byte)(1 << r.Next(8)); break;
                case 1: damaged[at] = (byte)r.Next(256); break;
                default:    // a word a little larger or smaller
                    at &= ~3;
                    if (at + 4 <= good.Length) BitConverter.TryWriteBytes(damaged.AsSpan(at), BitConverter.ToInt32(damaged, at) + r.Next(-2, 3) * 4);
                    break;
            }
        }
        return damaged.AsSpan(0, r.Next(16) == 0 ? r.Next(good.Length) : good.Length);
    }
}
