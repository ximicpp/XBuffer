using System;
using Game;
using XBufferNet;

// Changes of a Kitchen through the C# views, each the same as the one with its number in native/peer.cpp.
internal static class Ops {
    internal const int Count = 80;

    static Mode ModeOf(int v) => v % 3 == 0 ? Mode.run : v % 3 == 1 ? Mode.attack : Mode.dead;
    static Level LevelOf(int v) => v % 3 == 0 ? Level.low : v % 3 == 1 ? Level.zero : Level.high;
    static Pos PosOf(int v) => new Pos { x = v * 0.5f, y = -v };
    static Cell CellOf(int v) => new Cell { x = (short)(v % 5 - 2), y = (short)(v % 7 - 3) };
    static Shot ShotOf(int v) {
        var shot = Shot.Default;
        shot.id = (uint)v;
        shot.locked = v % 2 != 0;
        shot.star = (byte)(v % 200);
        shot.rolls[0] = v;
        shot.rolls[1] = v + 1;
        shot.rolls[2] = -v;
        shot.path[1] = PosOf(v);
        shot.table[1][2] = (short)v;
        shot.mark.@is = (byte)(v % 99);
        shot.seen[1] = v % 5 == 0;
        shot.code[4] = (byte)('a' + v % 26);
        return shot;
    }
    static void Fill(Item item, int v) {
        item.id = (uint)v;
        item.locked = v % 2 != 0;
        item.star = (byte)(v % 200);
        item.price.Reset();
        if (v % 3 == 0) item.price.Set(v);
        item.last.Reset();
        if (v % 4 == 0) item.last.Set(ModeOf(v));
        item.mark.@is = (byte)(v % 99);
    }
    static void Fill(Hero hero, int v, ReadOnlySpan<byte> t) {
        hero.id = (uint)v;
        hero.alive = v % 2 != 0;
        hero.power = v * 0.25;
        hero.marks[v & 3] = (ushort)v;
        hero.name.Set(t);
        Fill(hero.bag.Add(), v);
    }

    internal static void Make(XBuffer<Kitchen> buffer, ReadOnlySpan<Change> changes, ReadOnlySpan<byte> texts) {
        foreach (ref readonly Change c in changes) {
            if (c.op == 78) buffer.Tidy();
            else Make(buffer.Root, c.op, c.i, c.j, c.v, texts.Slice(0, c.length));
            texts = texts.Slice(c.length);
        }
    }

    // In functions of their own: only they need an object for what the lambda captures.
    static void RemoveHeroes(Kitchen k, int v) => k.heroes.RemoveAll(hero => hero.id % 8 == (uint)v % 8);
    static void RemoveScores(Kitchen k, int v) => k.scores.RemoveAll(x => x % 4 == v % 4);

    static void Make(Kitchen k, int op, int i, int j, int v, ReadOnlySpan<byte> t) {
        ulong wide = (ulong)j * 0x1555555555555555;     // over the whole range, signs too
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
            case 2: Fill(k.item, v); break;
            case 3:
                k.shot = ShotOf(v);
                k.mark.@is = (byte)v;
                break;
            case 4: k.title.Set(t); break;
            case 5: k.tags[i % 2].Set(t); break;
            case 6:
                k.quad[i % 4] = v;
                k.path[j % 2] = PosOf(v);
                k.switches[j % 3] = v % 2 != 0;
                break;
            case 7:
                k.maybe.Reset();
                k.maybe_pos.Reset();
                if (v % 2 != 0) {
                    k.maybe.Set(v);
                    k.maybe_pos.Set(PosOf(v));
                }
                break;
            case 8: k.maybe_name.Emplace().Set(t); break;
            case 9: k.maybe_name.Reset(); break;
            case 10: Fill(k.maybe_hero.Emplace(), v, t); break;
            case 11: k.maybe_hero.Reset(); break;
            case 12: Fill(k.pair[i % 2], v, t); break;
            case 13: Fill(k.hero, v, t); break;
            case 14: k.scores.Add(v); break;
            case 15: k.scores.Insert(i % (k.scores.Count + 1), v); break;
            case 16: if (k.scores.Count != 0) k.scores.RemoveAt(i % k.scores.Count); break;
            case 17: {
                Span<int> values = stackalloc int[j * 8];
                for (int n = 0; n < values.Length; ++n) values[n] = v + n;
                if (i % 2 != 0) k.scores.Assign(values);
                else k.scores.AddRange(values);
                break;
            }
            case 18: if (k.scores.Count != 0) k.scores[i % k.scores.Count] = v; break;
            case 19: k.scores.Reserve(k.scores.Count + j); break;
            case 20: k.doubles.Add(v * 0.75); break;
            case 21: k.letters.Add((byte)('a' + v % 26)); break;
            case 22: k.bits.Add(v % 2 != 0); break;
            case 23: k.modes.Add(ModeOf(v)); break;
            case 24: Fill(k.items.Add(), v); break;
            case 25: Fill(k.items.Insert(i % (k.items.Count + 1)), v); break;
            case 26: if (k.items.Count != 0) k.items.RemoveAt(i % k.items.Count); break;
            case 27: if (k.items.Count != 0) Fill(k.items[i % k.items.Count], v); break;
            case 28: k.items.Resize(j); break;
            case 29: {
                var maybe = k.maybes.Add();
                if (v % 2 != 0) maybe.Set(v);
                break;
            }
            case 30: {
                var triple = new int_x3();
                triple[0] = v;
                triple[1] = j;
                triple[2] = -v;
                k.triples.Add(triple);
                break;
            }
            case 31: if (k.maybes.Count != 0) k.maybes.RemoveAt(i % k.maybes.Count); break;
            case 32: k.lines.Add(t); break;
            case 33: k.lines.Resize(j); break;
            case 34: k.lines.Insert(i % (k.lines.Count + 1), t); break;
            case 35: if (k.lines.Count != 0) k.lines.RemoveAt(i % k.lines.Count); break;
            case 36: if (k.lines.Count != 0) k.lines[i % k.lines.Count].Set(t); break;
            case 37: k.grid.Add(); break;
            case 38: case 39: if (k.grid.Count != 0) k.grid[i % k.grid.Count].Add(v); break;
            case 40: if (k.grid.Count != 0) k.grid.RemoveAt(i % k.grid.Count); break;
            case 41: case 42: Fill(k.heroes.Add(), v, t); break;
            case 43: Fill(k.heroes.Insert(i % (k.heroes.Count + 1)), v, t); break;
            case 44: if (k.heroes.Count != 0) k.heroes.RemoveAt(i % k.heroes.Count); break;
            case 45: RemoveHeroes(k, v); break;
            case 46: if (k.heroes.Count != 0) k.heroes[i % k.heroes.Count].name.Set(t); break;
            case 47: if (k.heroes.Count != 0) Fill(k.heroes[i % k.heroes.Count].bag.Add(), v); break;
            case 48:
                if (k.heroes.Count != 0) {
                    var bag = k.heroes[i % k.heroes.Count].bag;
                    if (bag.Count != 0) bag.RemoveAt(j % bag.Count);
                }
                break;
            case 49: RemoveScores(k, v); break;
            case 50: if (k.heroes.Count != 0) k.hero.CopyFrom(k.heroes[i % k.heroes.Count]); break;
            case 51: k.title.Append(t); break;
            case 52: k.heroes.Add().CopyFrom(k.hero); break;
            case 53: k.ledger.Set((long)wide, (ushort)v); break;
            case 54: k.quests.Set((uint)j, v); break;
            case 55: k.quests.Remove((uint)j); break;
            case 56: if (v % 4 != 0) k.weights.Set((byte)j, v * 0.5); else k.weights.Remove((byte)j); break;
            case 57: if (v % 4 != 0) k.guids.Set(wide, v % 3 == 0); else k.guids.Remove(wide); break;
            case 58: if (v % 4 != 0) k.by_level.Set(LevelOf(j), ShotOf(v)); else k.by_level.Remove(LevelOf(j)); break;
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
                if (v % 4 != 0) k.small.GetOrAdd((sbyte)(wide >> 56)).Set(t);
                else k.small.Remove((sbyte)(wide >> 56));
                break;
            case 71:
                k.by_id.Reserve(k.by_id.Count + j);
                k.lines.Reserve(k.lines.Count + j);
                break;
            case 72: k.shots.Add(ShotOf(v)); break;
            case 73: k.shots.Insert(i % (k.shots.Count + 1), ShotOf(v)); break;
            case 74: if (k.shots.Count != 0) k.shots.RemoveAt(i % k.shots.Count); break;
            case 75: if (v % 4 != 0) k.cells.GetOrAdd(CellOf(j)) += v; else k.cells.Remove(CellOf(j)); break;
            case 76: Fill(k.areas.GetOrAdd(CellOf(j)), v, t); break;
            case 77: k.areas.Remove(CellOf(j)); break;
            default:
                switch (v % 16) {
                    case 0: k.scores.Clear(); break;
                    case 1: k.lines.Clear(); break;
                    case 2: k.heroes.Clear(); break;
                    case 3: k.by_name.Clear(); break;
                    case 4: k.small.Clear(); break;
                    case 5: k.by_id.Clear(); break;
                    case 6: k.stats.Clear(); break;
                    case 7: k.title.Clear(); break;
                    case 8: k.grid.Clear(); break;
                    case 9: k.areas.Clear(); break;
                    case 10: k.shots.Clear(); break;
                    default: k.items.Clear(); break;
                }
                break;
        }
    }

    // Every field, read through the views: Digest of native/peer.cpp.

    internal static ulong Digest(Kitchen k) {
        var d = Fnv.New();
        d.U(k.i8).U(k.u8).U(k.i16).U(k.u16).U((short)k.old).U(k.i32).U(k.u32).U(k.i64).U((long)k.u64).F(k.f32);
        d.U((uint)k.region).D(k.f64).U(k.flag).U(k.letter).U(k.raw).U((byte)k.mode).U((int)k.level);
        Add(ref d, k.pos);
        Add(ref d, k.item);
        Add(ref d, k.shot);
        Add(ref d, k.mark);
        for (int i = 0; i < k.switches.Length; ++i) d.U(k.switches[i]);
        Add(ref d, k.hero);
        foreach (Hero x in k.pair) Add(ref d, x);
        d.U(k.maybe_hero.HasValue);
        if (k.maybe_hero.TryGetValue(out Hero held)) Add(ref d, held);
        Add(ref d, k.maybe);
        d.U(k.maybe_pos.HasValue);
        if (k.maybe_pos.TryGetValue(out Pos pos)) Add(ref d, pos);
        d.U(k.maybe_name.HasValue);
        if (k.maybe_name.HasValue) d.S(k.maybe_name.Value.Utf8);
        d.S(k.title.Utf8);
        foreach (XString x in k.tags) d.S(x.Utf8);
        foreach (int x in k.quad) d.U(x);
        foreach (Pos x in k.path) Add(ref d, x);

        d.U(k.scores.Count);
        foreach (int x in k.scores) d.U(x);
        d.U(k.doubles.Count);
        foreach (double x in k.doubles.Span) d.D(x);
        d.S(k.letters.Span, k.letters.Count);
        d.U(k.bits.Count);
        foreach (bool x in k.bits) d.U(x);
        d.U(k.modes.Count);
        for (int i = 0; i < k.modes.Count; ++i) d.U((byte)k.modes[i]);
        d.U(k.shots.Count);
        foreach (ref Shot x in k.shots) Add(ref d, x);
        d.U(k.items.Count);
        foreach (Item x in k.items) Add(ref d, x);
        d.U(k.maybes.Count);
        foreach (var x in k.maybes) Add(ref d, x);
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

        d.U(k.quests.Count);
        foreach (var (key, value) in k.quests) d.U(key).U(value);
        d.U(k.weights.Count);
        foreach (var (key, value) in k.weights) d.U(key).D(value);
        d.U(k.ledger.Count);
        foreach (var (key, value) in k.ledger) d.U(key).U(value);
        d.U(k.guids.Count);
        foreach (var (key, value) in k.guids) d.U((long)key).U(value);
        d.U(k.by_level.Count);
        foreach (var (key, value) in k.by_level) Add(ref d.U((int)key), value);
        d.U(k.by_id.Count);
        foreach (var (key, value) in k.by_id) Add(ref d.U(key), value);
        d.U(k.groups.Count);
        foreach (var (key, value) in k.groups) {
            d.U(key).U(value.Count);
            foreach (long x in value) d.U(x);
        }
        d.U(k.small.Count);
        foreach (var (key, value) in k.small) d.U(key).S(value.Utf8);
        d.U(k.stats.Count);
        foreach (var (key, value) in k.stats) d.S(key.Utf8).U(value);
        d.U(k.totals.Count);
        foreach (var (key, value) in k.totals) d.S(key.Utf8).U(value);
        d.U(k.by_name.Count);
        foreach (var (key, value) in k.by_name) Add(ref d.S(key.Utf8), value);
        d.U(k.aliases.Count);
        foreach (var (key, value) in k.aliases) d.S(key.Utf8).S(value.Utf8);
        d.U(k.cells.Count);
        foreach (var (key, value) in k.cells) d.U(key.x).U(key.y).U(value);
        d.U(k.areas.Count);
        foreach (var (key, value) in k.areas) Add(ref d.U(key.x).U(key.y), value);
        return d.Hash;
    }

    static void Add(ref Fnv d, Pos p) => d.F(p.x).F(p.y);
    static void Add(ref Fnv d, Mark m) => d.U(m.kind).U(m.@is).U(m.more);
    static void Add(ref Fnv d, XOptional<int> x) {
        d.U(x.HasValue);
        if (x.HasValue) d.U(x.Value);
    }
    static void Add(ref Fnv d, Item x) {
        d.U(x.id).U(x.count).U(x.locked).U(x.star);
        Add(ref d, x.price);
        d.U(x.last.HasValue);
        if (x.last.HasValue) d.U((byte)x.last.Value);
        Add(ref d, x.mark);
    }
    static void Add(ref Fnv d, in Shot x) {
        d.U(x.id).U(x.count).U(x.locked).U(x.star);
        foreach (int roll in x.rolls) d.U(roll);
        for (int i = 0; i < x.path.Length; ++i) Add(ref d, x.path[i]);
        foreach (short_x3 row in x.table)
            foreach (short number in row) d.U(number);
        Add(ref d, x.mark);
        d.U(x.seen[0]).U(x.seen[1]);
        foreach (byte letter in x.code) d.U(letter);
    }
    static void Add(ref Fnv d, Hero h) {
        d.U(h.id).U(h.alive);
        foreach (byte letter in h.initials) d.U(letter);
        d.S(h.name.Utf8).U(h.bag.Count);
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
