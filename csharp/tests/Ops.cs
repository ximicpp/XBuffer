using System;
using Game;
using XBufferNet;

// Edits of a Kitchen through the C# views, each the same as the one with its
// number in native/peer.cpp.
internal static class Ops {
    internal const int Count = 72;

    static Mode ModeOf(int v) => v % 3 == 0 ? Mode.run : v % 3 == 1 ? Mode.attack : Mode.dead;
    static Level LevelOf(int v) => v % 3 == 0 ? Level.low : v % 3 == 1 ? Level.zero : Level.high;
    static Pos PosOf(int v) => new Pos { x = v * 0.5f, y = -v };
    static Event EventOf(int v) => (v % 5) switch {
        0 => default,
        1 => new Damage { amount = v, source = -v },
        2 => new Heal { amount = v },
        3 => ModeOf(v),
        _ => v * -1000003L,
    };
    static Item ItemOf(int v) {
        var item = new Item { id = (uint)v, count = (ushort)(v * 7), locked = v % 2 != 0, star = (byte)(v % 200) };
        item.rolls[0] = v;
        item.rolls[1] = v + 1;
        item.rolls[2] = -v;
        item.path[1] = PosOf(v);
        var row = item.table[1];
        row[2] = (short)v;
        item.table[1] = row;
        if (v % 3 == 0) item.price = v;
        if (v % 4 == 0) item.last = ModeOf(v);
        item.mark.kind = (ushort)v;
        item.mark.@is = (byte)(v % 99);
        item.@event = EventOf(v);
        item.seen[1] = v % 5 == 0;
        return item;
    }
    static void Fill(Hero hero, int v, ReadOnlySpan<byte> t) {
        hero.id = (uint)v;
        hero.alive = v % 2 != 0;
        hero.power = v * 0.25;
        hero.marks.Set(v & 3, (ushort)v);
        hero.name.Set(t);
        hero.bag.Add(ItemOf(v));
    }

    // XError.Ok, or why an operation found no room.
    internal static XError Edit(XBuffer<Kitchen> buffer, int op, int i, int j, int v, ReadOnlySpan<byte> t) {
        try {
            Apply(buffer, op, i, j, v, t);
            return XError.Ok;
        } catch (XBufferException e) {
            return e.Error;
        }
    }

    static void Apply(XBuffer<Kitchen> buffer, int op, int i, int j, int v, ReadOnlySpan<byte> t) {
        var k = buffer.Root;
        switch (op) {
            case 0:
                k.i8 = (sbyte)v;
                k.u8 = (byte)v;
                k.i16 = (short)v;
                k.u16 = (ushort)v;
                k.i32 = v;
                k.u32 = (uint)v * 3;
                k.i64 = v * -5L;
                k.u64 = (ulong)v << 40;
                k.f32 = v * 0.5f;
                k.f64 = v * 0.125;
                break;
            case 1:
                k.flag = v % 2 != 0;
                k.letter = (byte)('a' + v % 26);
                k.raw = (byte)(v % 256);
                k.mode = ModeOf(v);
                k.level = LevelOf(v);
                k.region = v % 2 != 0 ? Region.west : Region.east;
                k.old = v % 2 != 0 ? Old.old_a : Old.old_b;
                k.pos = PosOf(v);
                break;
            case 2: k.item = ItemOf(v); break;
            case 3:
                k.mark = ItemOf(v).mark;
                k.@event = EventOf(v);
                break;
            case 4: k.title.Set(t); break;
            case 5: k.tags[i % 2].Set(t); break;
            case 6:
                k.quad.Set(i % 4, v);
                k.path.Set(j % 2, PosOf(v));
                k.switches.Set(j % 3, v % 2 != 0);
                break;
            case 7:
                k.maybe = v % 2 != 0 ? v : default(XOptional<int>);
                k.maybe_pos = v % 3 != 0 ? PosOf(v) : default(XOptional<Pos>);
                break;
            case 8: k.maybe_name.Emplace().Set(t); break;
            case 9: k.maybe_name.Reset(); break;
            case 10: Fill(k.maybe_hero.Emplace(), v, t); break;
            case 11: k.maybe_hero.Reset(); break;
            case 12: k.shape = v % 4 != 0 ? PosOf(v) : default(Kitchen_shape); break;
            case 13: Fill(k.hero, v, t); break;
            case 14: k.scores.Add(v); break;
            case 15: k.scores.Insert(i % (k.scores.Count + 1), v); break;
            case 16: if (k.scores.Count != 0) k.scores.RemoveAt(i % k.scores.Count); break;
            case 17: {
                Span<int> values = stackalloc int[j * 8];
                for (int n = 0; n < values.Length; ++n) values[n] = v + n;
                k.scores.Assign(values);
                break;
            }
            case 18: if (k.scores.Count != 0) k.scores.Set(i % k.scores.Count, v); break;
            case 19: k.scores.Reserve(k.scores.Count + j); break;
            case 20: k.doubles.Add(v * 0.75); break;
            case 21: k.letters.Add((byte)('a' + v % 26)); break;
            case 22: k.bits.Add(v % 2 != 0); break;
            case 23: k.modes.Add(ModeOf(v)); break;
            case 24: k.items.Add(ItemOf(v)); break;
            case 25: k.items.Insert(i % (k.items.Count + 1), ItemOf(v)); break;
            case 26: if (k.items.Count != 0) k.items.RemoveAt(i % k.items.Count); break;
            case 27: if (k.items.Count != 0) k.items.Set(i % k.items.Count, ItemOf(v)); break;
            case 28: k.maybes.Add(v % 2 != 0 ? v : default(XOptional<int>)); break;
            case 29: k.events.Add(EventOf(v)); break;
            case 30: {
                var triple = new int_x3();
                triple[0] = v;
                triple[1] = j;
                triple[2] = -v;
                k.triples.Add(triple);
                break;
            }
            case 31: if (k.events.Count != 0) k.events.RemoveAt(i % k.events.Count); break;
            case 32: case 33: k.lines.Add().Set(t); break;
            case 34: k.lines.Insert(i % (k.lines.Count + 1)).Set(t); break;
            case 35: if (k.lines.Count != 0) k.lines.RemoveAt(i % k.lines.Count); break;
            case 36: if (k.lines.Count != 0) k.lines[i % k.lines.Count].Set(t); break;
            case 37: k.grid.Add(); break;
            case 38: case 39: if (k.grid.Count != 0) k.grid[i % k.grid.Count].Add(v); break;
            case 40: if (k.grid.Count != 0) k.grid.RemoveAt(i % k.grid.Count); break;
            case 41: case 42: Fill(k.heroes.Add(), v, t); break;
            case 43: Fill(k.heroes.Insert(i % (k.heroes.Count + 1)), v, t); break;
            case 44: case 45: if (k.heroes.Count != 0) k.heroes.RemoveAt(i % k.heroes.Count); break;
            case 46: if (k.heroes.Count != 0) k.heroes[i % k.heroes.Count].name.Set(t); break;
            case 47: if (k.heroes.Count != 0) k.heroes[i % k.heroes.Count].bag.Add(ItemOf(v)); break;
            case 48:
                if (k.heroes.Count != 0) {
                    var bag = k.heroes[i % k.heroes.Count].bag;
                    if (bag.Count != 0) bag.RemoveAt(j % bag.Count);
                }
                break;
            case 49: k.ids.Add((uint)j); break;
            case 50: k.ids.Remove((uint)j); break;
            case 51: _ = v % 2 != 0 ? k.mode_set.Add(ModeOf(j)) : k.mode_set.Remove(ModeOf(j)); break;
            case 52: k.words.Add(t); break;
            case 53: k.words.Remove(t); break;
            case 54: k.quests.Set((uint)j, v); break;
            case 55: k.quests.Remove((uint)j); break;
            case 56: if (v % 4 != 0) k.weights.Set((byte)j, v * 0.5); else k.weights.Remove((byte)j); break;
            case 57: if (v % 4 != 0) k.by_price.Set(j * 0.25f - 2, v); else k.by_price.Remove(j * 0.25f - 2); break;
            case 58: if (v % 4 != 0) k.by_level.Set(LevelOf(j), ItemOf(v)); else k.by_level.Remove(LevelOf(j)); break;
            case 59: Fill(k.by_id.GetOrAdd((uint)j), v, t); break;
            case 60: k.by_id.Remove((uint)j); break;
            case 61: k.groups.GetOrAdd((short)(j - 8)).Add(v); break;
            case 62: k.groups.Remove((short)(j - 8)); break;
            case 63: k.stats.Set(t, v); break;
            case 64: k.stats.Remove(t); break;
            case 65: if (v % 3 != 0) k.totals.Set(t, v); else k.totals.Remove(t); break;
            case 66: Fill(k.by_name.GetOrAdd(t), v, t); break;
            case 67: k.by_name.Remove(t); break;
            case 68: k.aliases.GetOrAdd(t).Set(t); break;
            case 69: k.aliases.Remove(t); break;
            case 70:
                switch (v % 16) {
                    case 0: k.scores.Clear(); break;
                    case 1: k.lines.Clear(); break;
                    case 2: k.heroes.Clear(); break;
                    case 3: k.by_name.Clear(); break;
                    case 4: k.words.Clear(); break;
                    case 5: k.by_id.Clear(); break;
                    case 6: k.stats.Clear(); break;
                    case 7: k.ids.Clear(); break;
                    case 8: k.grid.Clear(); break;
                    default: k.items.Clear(); break;
                }
                break;
            case 71: {
                ulong key = (ulong)j * 0x1555555555555555;      // over the whole range, signs too
                if (v % 4 != 0) {
                    k.small.Add((sbyte)(key >> 56));
                    k.ports.Add((ushort)(key >> 48));
                    k.ledger.Add((long)key);
                    k.guids.Add(key);
                    k.points.Add((long)key);
                } else {
                    k.small.Remove((sbyte)(key >> 56));
                    k.ports.Remove((ushort)(key >> 48));
                    k.ledger.Remove((long)key);
                    k.guids.Remove(key);
                    k.points.Remove((long)key);
                }
                break;
            }
            default: buffer.Relayout(); break;
        }
    }

    // ---- every field, read through the views: the Digest of native/peer.cpp ----

    internal static ulong Digest(Kitchen k) {
        var d = Fnv.New();
        d.U(k.i8).U(k.u8).U(k.i16).U(k.u16).U(k.i32).U(k.u32).U(k.i64).U((long)k.u64).F(k.f32).D(k.f64);
        d.U(k.flag).U(k.letter).U(k.raw).U((byte)k.mode).U((int)k.level).U((uint)k.region).U((short)k.old);
        Add(ref d, k.pos);
        Add(ref d, k.item);
        Add(ref d, k.mark);
        Add(ref d, k.hero);
        d.S(k.title.Utf8);
        foreach (int x in k.quad) d.U(x);
        foreach (Pos x in k.path) Add(ref d, x);
        foreach (XString x in k.tags) d.S(x.Utf8);
        for (int i = 0; i < k.switches.Length; ++i) d.U(k.switches[i]);
        Add(ref d, k.maybe);
        d.U(k.maybe_pos.HasValue);
        if (k.maybe_pos.TryGetValue(out Pos pos)) Add(ref d, pos);
        d.U(k.maybe_name.HasValue);
        if (k.maybe_name.HasValue) d.S(k.maybe_name.Value.Utf8);
        d.U(k.maybe_hero.HasValue);
        if (k.maybe_hero.TryGetValue(out Hero held)) Add(ref d, held);
        Add(ref d, k.@event);
        d.U(k.shape.Index);
        if (k.shape.IsPos) Add(ref d, k.shape.AsPos);

        d.U(k.scores.Count);
        foreach (int x in k.scores) d.U(x);
        d.U(k.doubles.Count);
        foreach (double x in k.doubles.Span) d.D(x);
        d.S(k.letters.Span, k.letters.Count);
        d.U(k.bits.Count);
        foreach (bool x in k.bits) d.U(x);
        d.U(k.modes.Count);
        for (int i = 0; i < k.modes.Count; ++i) d.U((byte)k.modes[i]);
        d.U(k.items.Count);
        foreach (Item x in k.items) Add(ref d, x);
        d.U(k.maybes.Count);
        foreach (var x in k.maybes) Add(ref d, x);
        d.U(k.events.Count);
        foreach (Event x in k.events) Add(ref d, x);
        d.U(k.triples.Count);
        foreach (int_x3 x in k.triples) d.U(x[0]).U(x[1]).U(x[2]);
        d.U(k.lines.Count);
        foreach (XString x in k.lines) d.S(x.Utf8);
        d.U(k.grid.Count);
        foreach (XVector<int> row in k.grid) {
            d.U(row.Count);
            foreach (int x in row) d.U(x);
        }
        d.U(k.heroes.Count);
        foreach (Hero x in k.heroes) Add(ref d, x);

        d.U(k.ids.Count);
        foreach (uint x in k.ids) d.U(x);
        d.U(k.mode_set.Count);
        for (int i = 0; i < k.mode_set.Count; ++i) d.U((byte)k.mode_set[i]);
        d.U(k.small.Count);
        foreach (sbyte x in k.small) d.U(x);
        d.U(k.ports.Count);
        foreach (ushort x in k.ports) d.U(x);
        d.U(k.ledger.Count);
        foreach (long x in k.ledger) d.U(x);
        d.U(k.guids.Count);
        foreach (ulong x in k.guids) d.U((long)x);
        d.U(k.points.Count);
        foreach (double x in k.points) d.D(x);
        d.U(k.words.Count);
        foreach (XKeyString x in k.words) d.S(x.Utf8);
        d.U(k.quests.Count);
        foreach (var (key, value) in k.quests) d.U(key).U(value);
        d.U(k.weights.Count);
        foreach (var (key, value) in k.weights) d.U(key).D(value);
        d.U(k.by_price.Count);
        foreach (var (key, value) in k.by_price) d.F(key).U(value);
        d.U(k.by_level.Count);
        foreach (var (key, value) in k.by_level) Add(ref d.U((int)key), value);
        d.U(k.by_id.Count);
        foreach (var (key, value) in k.by_id) Add(ref d.U(key), value);
        d.U(k.groups.Count);
        foreach (var (key, value) in k.groups) {
            d.U(key).U(value.Count);
            foreach (long x in value) d.U(x);
        }
        d.U(k.stats.Count);
        foreach (var (key, value) in k.stats) d.S(key.Utf8).U(value);
        d.U(k.totals.Count);
        foreach (var (key, value) in k.totals) d.S(key.Utf8).U(value);
        d.U(k.by_name.Count);
        foreach (var (key, value) in k.by_name) Add(ref d.S(key.Utf8), value);
        d.U(k.aliases.Count);
        foreach (var (key, value) in k.aliases) d.S(key.Utf8).S(value.Utf8);
        return d.Hash;
    }

    internal static ulong Hash(Hero h) {
        var d = Fnv.New();
        Add(ref d, h);
        return d.Hash;
    }
    internal static ulong Hash(XString text) {
        var d = Fnv.New();
        return d.S(text.Utf8).Hash;
    }
    internal static ulong Hash(XVector<int> row) {
        var d = Fnv.New();
        foreach (int x in row) d.U(x);
        return d.Hash;
    }

    static void Add(ref Fnv d, Pos p) => d.F(p.x).F(p.y);
    static void Add(ref Fnv d, Mark m) => d.U(m.kind).U(m.@is);
    static void Add(ref Fnv d, XOptional<int> x) {
        d.U(x.HasValue);
        if (x.HasValue) d.U(x.Value);
    }
    static void Add(ref Fnv d, Event e) {
        d.U(e.Index);
        if (e.IsDamage) d.U(e.AsDamage.amount).U(e.AsDamage.source);
        else if (e.IsHeal) d.U(e.AsHeal.amount);
        else if (e.IsMode) d.U((byte)e.AsMode);
        else if (e.IsLong) d.U(e.AsLong);
    }
    static void Add(ref Fnv d, Item x) {
        d.U(x.id).U(x.count).U(x.locked).U(x.star);
        for (int i = 0; i < x.rolls.Length; ++i) d.U(x.rolls[i]);
        for (int i = 0; i < x.path.Length; ++i) Add(ref d, x.path[i]);
        for (int i = 0; i < x.table.Length; ++i)
            for (int n = 0; n < x.table[i].Length; ++n) d.U(x.table[i][n]);
        Add(ref d, x.price);
        d.U(x.last.HasValue);
        if (x.last.HasValue) d.U((byte)x.last.Value);
        Add(ref d, x.mark);
        Add(ref d, x.@event);
        d.U(x.seen[0]).U(x.seen[1]);
    }
    static void Add(ref Fnv d, Hero h) {
        d.U(h.id).U(h.alive).S(h.name.Utf8).U(h.bag.Count);
        foreach (Item x in h.bag) Add(ref d, x);
        d.D(h.power);
        foreach (ushort mark in h.marks) d.U(mark);
    }
}

// FNV-1a over 8 bytes for each number, sign or zero extended.
internal struct Fnv {
    internal ulong Hash;
    internal static Fnv New() => new Fnv { Hash = 0xcbf29ce484222325 };
}
internal static class FnvAdd {
    const ulong Prime = 0x100000001b3;
    internal static ref Fnv U(this ref Fnv f, long v) {
        for (int i = 0; i < 64; i += 8) f.Hash = (f.Hash ^ (byte)(v >> i)) * Prime;
        return ref f;
    }
    internal static ref Fnv U(this ref Fnv f, bool v) => ref f.U(v ? 1L : 0L);
    internal static ref Fnv F(this ref Fnv f, float v) => ref f.U((uint)BitConverter.SingleToInt32Bits(v));
    internal static ref Fnv D(this ref Fnv f, double v) => ref f.U(BitConverter.DoubleToInt64Bits(v));
    internal static ref Fnv S(this ref Fnv f, ReadOnlySpan<byte> v) {
        f.U(v.Length);
        foreach (byte b in v) f.Hash = (f.Hash ^ b) * Prime;
        return ref f;
    }
    // XVector<char>: each one a number.
    internal static ref Fnv S(this ref Fnv f, ReadOnlySpan<byte> v, int count) {
        f.U(count);
        foreach (byte b in v) f.U(b);
        return ref f;
    }
}
