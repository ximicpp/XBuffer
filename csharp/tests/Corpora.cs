using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using Corpus;
using XBufferNet;

// The messages that earlier releases wrote (tests/compat): C# reads the
// content that their writers saw, and after the same edits has the content
// that they had. The digests and the edits are those of compat_corpus.cpp.
internal static class Corpora {
    sealed class Entry {
        internal string Name;
        internal byte[] Bytes;
        internal readonly Dictionary<string, ulong> Digests = new Dictionary<string, ulong>();
    }

    internal static void Run(string directory) {
        var files = Directory.GetFiles(directory, "*.xcorpus");
        Array.Sort(files, StringComparer.Ordinal);
        Test.Doing = directory;
        Test.Require(files.Length != 0, "no corpora");
        foreach (string file in files) {
            var entries = Read(File.ReadAllBytes(file));
            int messages = 0;
            foreach (var e in entries.Values) {
                Test.Doing = file + ", " + e.Name;
                if (!e.Name.StartsWith("w.", StringComparison.Ordinal)) continue;
                foreach (var link in new[] { XLink.FromServer, XLink.FromClient }) {
                    using var buffer = new XBuffer<World>(link);
                    Test.Require(buffer.Load(e.Bytes) == XError.Ok, "refused");
                    Test.Require(Digest(buffer.Root) == e.Digests["content"], "other content");
                    Edit(buffer.Root);
                    Test.Require(Digest(buffer.Root) == e.Digests["edited"], "other content after the edits");
                    using var again = new XBuffer<World>(XLink.FromClient);
                    Test.Require(again.Load(buffer.Wire) == XError.Ok && Digest(again.Root) == e.Digests["edited"], "sent on");
                    ++messages;
                }
            }
            foreach (string stream in new[] { "d.cmp", "d.touch", "d.touches", "d.digest", "d.whole" })
                messages += Deltas<World>(file, Digest, "content", Chain(entries, stream));
            messages += Deltas<World>(file, Digest, "content", new List<Entry> { entries["d.join"], entries["d.cmp.3"], entries["d.cmp.4"] });
            // The newer version of a type that grew reads both.
            foreach (var (name, digest) in new[] { ("f.v1.wire", "other"), ("f.v2.wire", "content") }) {
                Test.Doing = file + ", " + name;
                using var player = new XBuffer<Player>(XLink.FromClient);
                Test.Require(player.Load(entries[name].Bytes) == XError.Ok && Digest(player.Root) == entries[name].Digests[digest], name);
                ++messages;
            }
            messages += Deltas<Player>(file, Digest, "content", Chain(entries, "f.d"));
            Test.Require(messages >= 40, "only " + messages + " messages");
            Console.WriteLine("ok  " + Path.GetFileNameWithoutExtension(file) + ": " + messages + " messages");
        }
    }

    static List<Entry> Chain(Dictionary<string, Entry> entries, string name) {
        var chain = new List<Entry>();
        while (entries.TryGetValue(name + "." + chain.Count, out var e)) chain.Add(e);
        return chain;
    }

    static int Deltas<R>(string file, Func<R, ulong> digest, string content, List<Entry> chain) where R : struct, IXView<R>, IXRoot {
        foreach (var link in new[] { XLink.FromServer, XLink.FromClient }) {
            using var replica = new XBuffer<R>(link);
            foreach (var e in chain) {
                Test.Doing = file + ", " + e.Name;
                Test.Require(replica.ApplyDelta(e.Bytes) == XError.Ok, "refused");
                Test.Require(digest(replica.Root) == e.Digests[content], "other content");
            }
        }
        return chain.Count * 2;
    }

    // XBUFFER-COMPAT-CORPUS 1, `version ...`, then `entry name bytes
    // digest=...` lines, each followed by the bytes and a line end; `end`.
    static Dictionary<string, Entry> Read(byte[] file) {
        int at = 0;
        string Line() {
            int end = Array.IndexOf(file, (byte)'\n', at), start = at;
            at = end + 1;
            return Encoding.ASCII.GetString(file, start, end - start);
        }
        Test.Require(Line() == "XBUFFER-COMPAT-CORPUS 1" && Line().StartsWith("version "), "not a corpus");
        var entries = new Dictionary<string, Entry>();
        for (string line = Line(); line != "end"; line = Line()) {
            var words = line.Split(' ');
            int bytes = int.Parse(words[2], CultureInfo.InvariantCulture);
            var e = new Entry { Name = words[1], Bytes = file.AsSpan(at, bytes).ToArray() };
            at += bytes + 1;
            for (int i = 3; i < words.Length; ++i) {
                var pair = words[i].Split('=');
                e.Digests[pair[0]] = ulong.Parse(pair[1], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
            }
            entries.Add(e.Name, e);
        }
        return entries;
    }

    // ---- content ----

    static void Add(ref Fnv f, Item item) {
        f.U(item.id).U(item.equipped).U((byte)item.kind).U(item.count).D(item.weight).S(item.name.Utf8).U(item.stats.Count);
        foreach (ushort x in item.stats) f.U(x);
    }
    static ulong Digest(World w) {
        var f = Fnv.New();
        f.U((long)w.seed).U(w.i8).U(w.u8).U(w.i16).U(w.i32).U(w.u32).F(w.f32).U(w.i64).D(w.f64);
        f.U(w.flag).U((byte)w.kind).U(w.u16).S(w.title.Utf8).S(w.code.Utf8);
        f.U(w.units.Count);
        foreach (Unit u in w.units) {
            f.U(u.hp).F(u.pos.x).F(u.pos.y).F(u.pos.z);
            foreach (short x in u.slots) f.U(x);
            f.S(u.tag.Utf8).U(u.flags);
        }
        f.U(w.items.Count);
        foreach (Item item in w.items) Add(ref f, item);
        f.U(w.by_id.Count);
        foreach (var (key, item) in w.by_id) Add(ref f.U(key), item);
        f.U(w.tags.Count);
        foreach (uint x in w.tags) f.U(x);
        f.U(w.counters.Count);
        foreach (var (key, value) in w.counters) f.S(key.Utf8).U(value);
        f.U(w.names.Count);
        foreach (XString x in w.names) f.S(x.Utf8);
        f.U(w.big.Count);
        foreach (ulong x in w.big) f.U((long)x);
        f.U(w.motd.HasValue);
        if (w.motd.HasValue) f.S(w.motd.Value.Utf8);
        f.U(w.level.HasValue);
        if (w.level.HasValue) f.U(w.level.Value);
        // The variant as it lies there: eight bytes, the index, zeros.
        f.U(w.choice.Index);
        long held = w.choice.IsPair ? (uint)w.choice.AsPair.a | (long)w.choice.AsPair.b << 32 :
                    w.choice.IsLong ? w.choice.AsLong : w.choice.IsKind ? (long)w.choice.AsKind : 0;
        f.U(held).U(w.choice.Index);
        return f.Hash;
    }
    static ulong Digest(Player p) {
        var f = Fnv.New();
        f.U((long)p.uid).U(p.gold).U(p.gems).S(p.nick.Utf8).U(p.heroes.Count);
        foreach (Hero h in p.heroes) f.U(h.id).U(h.level).S(h.name.Utf8).U(h.star);
        f.U(p.vip);
        return f.Hash;
    }

    // ---- edits ----

    struct SplitMix {
        internal ulong State;
        internal ulong Next() {
            ulong z = State += 0x9e3779b97f4a7c15;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
            z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
            return z ^ (z >> 31);
        }
        internal ulong Below(ulong n) => Next() % n;
        internal byte[] Text(ulong low, ulong high) {
            var text = new byte[low + Below(high - low + 1)];
            for (int i = 0; i < text.Length; ++i) text[i] = (byte)('a' + Below(26));
            return text;
        }
    }
    static void Fill(Item item, ref SplitMix random) {
        item.id = (uint)random.Next();
        item.equipped = random.Below(2) == 1;
        item.kind = (Kind)random.Below(4);
        item.count = (ushort)random.Next();
        item.weight = random.Below(1 << 20) / 64.0;
        item.name.Set(random.Text(0, 10));
        for (ulong n = random.Below(6); n != 0; --n) item.stats.Add((ushort)random.Next());
    }
    static void Edit(World w) {
        var random = new SplitMix { State = 0x5eed00ed5eed00ed };
        w.seed ^= 0x00ff00ff00ff00ff;
        w.f64 = w.f64 * 2.0 + 0.25;
        w.title.Set("a title edited by the receiver, long enough for a heap block");
        w.code.Set("short");
        var first = w.items[0];
        first.equipped = !first.equipped;
        first.name.Set("renamed by the receiver to need a heap block");
        first.stats.Add(0xbeef);
        w.items.RemoveAt(2);
        Fill(w.items.Add(), ref random);
        var last = w.units[w.units.Count - 1];
        last.hp = -1;
        last.tag.Set("u");
        w.units.RemoveAt(w.units.Count - 1);
        w.tags.Add(7);
        w.tags.Remove(w.tags[0]);
        w.counters.Set("edited-key", 42);
        Fill(w.by_id.GetOrAdd(-1), ref random);
        if (w.names.Count != 0) w.names.RemoveAt(w.names.Count - 1);
        for (int i = 0; i < 40; ++i) w.big.Add(random.Next());
        if (w.motd.HasValue) w.motd.Reset();
        else w.motd.Emplace().Set("a message of the day from the receiver");
        w.level = 5;
        w.choice = -9L;
    }
}
