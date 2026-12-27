using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using XBufferNet;

namespace Frozen;

// The frozen messages in tests/format/samples (README.md there says what the files are), without any C++: the text files say
// what the types are, and what the messages contain. This version reads them all, and writes those again byte for byte that do
// not depend on where a buffer puts its blocks. Fixed messages are not for C#; their types are in the hello.
internal static class Samples {
    internal static void Run() {
        Compact<Kinds>("kinds");
        Compact<Kinds>("empty");
        using (var empty = new XBuffer<View<Kinds>>()) Same(empty.Pack(), "empty.packed");
        Compact<Gaps>("padding");
        Compact<Player1>("player1");
        Compact<Player2>("player2");
        Compact<Player3>("player3");
        Compact<Town>("town");
        foreach (string image in new[] { "town.image", "town.marked", "town.foreign" }) {
            Image<Town>(image);
            Image<TownForPlayers>(image);
        }
        foreach (string player in new[] { "player1.packed", "player2.packed", "player3.packed" }) {
            PassOn<Player1>(player);
            PassOn<Player2>(player);
            PassOn<Player3>(player);
        }
        Handshake();
        Deltas<Town>();
        Deltas<TownForPlayers>();
        Console.WriteLine("ok  the frozen messages of the format");
    }

    internal static byte[] Bytes(string file) {
        using var stream = typeof(Samples).Assembly.GetManifestResourceStream(file) ?? throw new FileNotFoundException(file);
        var bytes = new byte[stream.Length];
        stream.ReadExactly(bytes);
        return bytes;
    }
    // Line 0 of a text file is the type, line 1 the content.
    internal static string Line(string name, int line) => Encoding.UTF8.GetString(Bytes(name + ".txt")).Split('\n')[line];

    static void Same(ReadOnlySpan<byte> bytes, string file) => Test.Require(bytes.SequenceEqual(Bytes(file)), "other bytes than " + file);

    static XBuffer<View<S>> Load<S>(XLink link, byte[] message) where S : struct, ISample {
        var buffer = new XBuffer<View<S>>();
        Test.Require(new XReceiver(link, message.Length).Load(buffer, message) == XError.Ok, "Load, " + link);
        return buffer;
    }

    // Receives a message in both ways. `packed`: what it is as a compact message.
    static void Receive<S>(XLink link, string file, string content, string packed) where S : struct, ISample {
        Test.Doing = file + " as " + typeof(S).Name;
        byte[] message = Bytes(file);
        using var loaded = Load<S>(link, message);
        using var committed = new XBuffer<View<S>>();
        var receiver = new XReceiver(link, message.Length);
        Test.Require(receiver.Prepare(committed, message.Length, out var room) == XError.Ok, "Prepare");
        message.CopyTo(room);
        Test.Require(receiver.Commit(committed, message.Length) == XError.Ok, "Commit");
        foreach (var buffer in new[] { loaded, committed }) {
            string read = buffer.Root.ToString();
            Test.Require(read == content, "it contains " + read + " instead of " + content);
            Same(buffer.Pack(), packed);
        }
    }
    // C# has no records as keys: these maps stay out of the comparison of the texts. They are in the bytes.
    static string Content(string name) => Regex.Replace(Line(name, 1), "by_key <[^<>]*>", "by_key -");

    static void Compact<S>(string name) where S : struct, ISample {
        Receive<S>(XLink.Untrusted, name + ".packed", Content(name), name + ".packed");
        Receive<S>(XLink.Trusted, name + ".packed", Content(name), name + ".packed");
    }

    // The memory of a buffer, with free blocks, room and signposts in use. C# goes on where C++ stopped, and gets the same as
    // in a buffer that started with the compact message.
    static void Image<S>(string file) where S : struct, ISample {
        Receive<S>(XLink.Trusted, file, Content("town"), "town.packed");
        byte[] image = Bytes(file);
        using var refused = new XBuffer<View<S>>();
        Test.Require(new XReceiver(XLink.Untrusted, image.Length).Load(refused, image) == XError.NotCompact, "an image from anywhere");
        using var buffer = Load<S>(XLink.Trusted, image);
        using var other = Load<S>(XLink.Untrusted, Bytes("town.packed"));
        for (int step = 0; step < 120; ++step) {
            Test.Require(buffer.Edit(step, Change) == XError.Ok && other.Edit(step, Change) == XError.Ok, "Edit");
            Test.Require(buffer.Pack().SequenceEqual(other.Pack()), "other bytes after step " + step);
        }
        Test.Require(buffer.Root.ToString() == other.Root.ToString(), "another content");
    }
    static void Change<S>(View<S> town, int step) where S : struct, ISample {
        string text = step % 3 == 0 ? step + " with more characters" : step.ToString();
        var byText = town.Field<XStringMapOf<XVector<ushort>>>("by_text");
        byText.GetOrAdd("key " + step * 11 % 47).Add((ushort)step);
        byText.Remove("key " + step * 7 % 101);
        var byRow = town.Field<XMapOf<short, XString>>("by_row");
        byRow.GetOrAdd((short)(step * 11 % 53 - 26)).Set(text);
        byRow.Remove((short)(step * 5 % 53 - 26));
        town.Field<XMapOf<ulong, XVector<double>>>("by_id").GetOrAdd((ulong)(1000 - step) << 30).Resize(step % 4);
        town.Field<XMap<uint, int>>("counts").Set((uint)(step * 13 % 40), -step);
        var parts = town.Field<XVectorOf<View<Part>>>("parts");
        parts.Insert(step % 5).Field<XString>("name").Set(text);
        parts.RemoveAt(step % 7);
        town.Field<XString>("name").Append(text);
        town.Field<XVector<uint>>("log").Insert(step % 11, (uint)step);
    }

    // A program with version S changes a message of another version and sends it on. The newest version finds what it would have
    // found without this detour.
    static void PassOn<S>(string file) where S : struct, ISample {
        Test.Doing = file + " passed on by " + typeof(S).Name;
        const string LONG = "a name that is much longer than the one before";
        using var buffer = Load<S>(XLink.Untrusted, Bytes(file));
        Test.Require(buffer.Edit(player => player.Field<XString>("name").Set(LONG)) == XError.Ok, "Edit");
        using var before = Load<Player3>(XLink.Untrusted, Bytes(file));
        using var after = Load<Player3>(XLink.Untrusted, buffer.Pack().ToArray());
        string expected = Regex.Replace(before.Root.ToString(), "name \"[^\"]*\"", "name \"" + LONG + "\"");
        Test.Require(after.Root.ToString() == expected, "it contains " + after.Root + " instead of " + expected);
    }

    static void Handshake() {
        Test.Doing = "program.hello";
        byte[] hello = Bytes("program.hello");
        Same(new XHandshake().Add<View<Player3>>().Add<View<Town>>().Add<View<Move2>>().Add<View<Hit>>().Hello(), "program.hello");
        Test.Require(new XHandshake().Add<View<Hit>>().Add<View<Move1>>().Add<View<Player1>>().Check(hello, out _) == XError.Ok,
                     "the first versions");
        Test.Require(new XHandshake().Add<View<Player2>>().Add<View<Kinds>>().Check(hello, out _) == XError.Ok, "the second version");
        Test.Require(new XHandshake().Add<View<Player2>>().Add<View<OtherMove>>().Check(hello, out var different) == XError.WrongType &&
                     different.Length == 1 && different[0] == "sample.Move", "a version of another line");
    }

    // Nine frames for one receiver. One that misses the first has to wait for the eighth, which starts again.
    static void Deltas<S>() where S : struct, ISample {
        using var buffer = new XBuffer<View<S>>();
        using var late = new XBuffer<View<S>>();
        var receiver = new XDeltaReceiver<View<S>>();
        var lateReceiver = new XDeltaReceiver<View<S>>();
        for (int i = 1; i <= 9; ++i) {
            Test.Doing = "town" + i + ".delta as " + typeof(S).Name;
            byte[] frame = Bytes("town" + i + ".delta");
            Test.Require(receiver.Apply(buffer, frame, 1 << 20) == XError.Ok, "Apply");
            Same(buffer.Pack(), "town" + i + ".packed");
            using var packed = Load<S>(XLink.Untrusted, Bytes("town" + i + ".packed"));
            Test.Require(buffer.Root.ToString() == packed.Root.ToString(), "another content");
            if (i == 1) continue;
            Test.Require(lateReceiver.Apply(late, frame, 1 << 20) == (i < 8 ? XError.NeedWhole : XError.Ok), "the late receiver");
            if (i >= 8) Same(late.Pack(), "town" + i + ".packed");
        }
    }
}

// ---------------------------------------------------------------- the types

// A record of the samples. `Read` names the C# types of its fields, in their order.
internal interface ISample {
    string File => null;                            // of a message: one with its fingerprint
    string Type => Samples.Line(Path.GetFileNameWithoutExtension(File), 0);
    (int offset, byte value)[] Start => null;       // the bytes of a new one that are not 0
    bool ToPlayers => false;
    void Read(Reading r);
}

internal struct Kinds : ISample {
    string ISample.File => "kinds.packed";
    (int, byte)[] ISample.Start => new[] { (46, (byte)7) };
    public void Read(Reading r) => r
        .Value<ulong>().Value<long>().Value<double>().Value<uint>().Value<int>().Value<float>().Value<ushort>().Value<short>()
        .Value<byte>().Value<sbyte>().Value<XBool>().Value<XBool>().Value<byte>().Value<Color>().Value<ushort>().Value<Level>()
        .Value<Point>().View<XString>().View<XString>().View<XString>().View<XString>().View<XString>().View<XString>()
        .View<XVector<byte>>().View<XVector<double>>().View<XVector<XBool>>().View<XVectorOf<XString>>()
        .View<XVectorOf<View<Part>>>().View<XVectorOf<XVector<uint>>>().View<XVector<Key>>().View<XVector<ulong>>()
        .View<XMap<uint, int>>().View<XMap<short, long>>().View<XMapOf<Level, XString>>().NotForUs()
        .View<XStringMapOf<View<Part>>>().View<XMapOf<byte, XStringMapOf<XVector<ushort>>>>()
        .Value<XOptional<uint>>().Value<XOptional<uint>>().View<XOptionalOf<XString>>().View<XOptionalOf<View<Part>>>()
        .View<XOptionalOf<XVector<byte>>>().Value<XOptional<double>>()
        .Array<ushort>(4).ArrayOf<XString>(2).Array<Point>(2).Array<XOptional<ushort>>(2).Spare(8);
}
internal struct Part : ISample {
    string ISample.Type => "{id u32, count i32, name string, marks [u16], weight ?f32}";
    public void Read(Reading r) =>
        r.Value<uint>().Value<int>().View<XString>().View<XVector<ushort>>().Value<XOptional<float>>();
}
internal struct Town : ISample {
    string ISample.File => "town.packed";
    public void Read(Reading r) => r
        .Value<ulong>().Value<uint>().View<XString>().View<XVector<uint>>().View<XVectorOf<View<Part>>>()
        .View<XStringMapOf<XVector<ushort>>>().View<XMapOf<short, XString>>().NotForUs().View<XMapOf<ulong, XVector<double>>>()
        .View<XMapOf<byte, XString>>().View<XMap<uint, int>>();
}
internal struct TownForPlayers : ISample {
    string ISample.File => "town.packed";
    bool ISample.ToPlayers => true;
    public void Read(Reading r) => default(Town).Read(r);
}
internal struct Gaps : ISample {
    string ISample.File => "padding.packed";
    public void Read(Reading r) => r.Value<byte>().Value<ulong>().View<XVector<Gap>>();
}
internal struct Player1 : ISample {
    string ISample.File => "player1.packed";
    public void Read(Reading r) => r.Value<ulong>().View<XString>().View<XVector<Stats1>>().Spare(16);
}
internal struct Player2 : ISample {
    string ISample.File => "player2.packed";
    public void Read(Reading r) => r.Value<ulong>().View<XString>().View<XVector<Stats2>>().Value<uint>().Spare(12);
}
internal struct Player3 : ISample {
    string ISample.File => "player3.packed";
    public void Read(Reading r) => r
        .Value<ulong>().View<XString>().View<XVector<Stats2>>().Value<uint>().Value<XOptional<uint>>().Value<XBool>().Spare(3);
}
// Only in the handshake.
internal struct Hit : ISample {
    string ISample.File => "hit.fixed";
    public void Read(Reading r) { }
}
internal struct Move1 : ISample {
    string ISample.File => "move1.fixed";
    public void Read(Reading r) { }
}
internal struct Move2 : ISample {
    string ISample.File => "move2.fixed";
    public void Read(Reading r) { }
}
internal struct OtherMove : ISample {
    string ISample.File => "move1.fixed";
    string ISample.Type => "sample.Move {unit u32, speed u32, rest spare8} from {unit u32, rest spare12}";
    public void Read(Reading r) { }
}

#pragma warning disable CS0649   // nobody writes these fields: they are read from messages
internal enum Color : byte { }
internal enum Level : int { }
internal struct Point {
    public float x, y;
    public override string ToString() => "{x " + Show.Any(x) + ", y " + Show.Any(y) + "}";
}
internal struct Key {
    public ushort zone;
    public short row;
    public uint number;
    public override string ToString() => "{zone " + zone + ", row " + row + ", number " + number + "}";
}
internal struct Gap {
    public byte kind;
    public uint id;
    public ushort end;
    public override string ToString() => "{kind " + kind + ", id " + id + ", end " + end + "}";
}
internal struct Stats1 {
    public int attack, rest;
    public override string ToString() => "{attack " + attack + ", rest " + Show.Hex(BitConverter.GetBytes(rest)) + "}";
}
internal struct Stats2 {
    public int attack;
    public short defense;
    public XBool ready;
    public byte rest;
    public override string ToString() =>
        "{attack " + attack + ", defense " + defense + ", ready " + Show.Any(ready) + ", rest " + Show.Hex(new[] { rest }) + "}";
}

#pragma warning restore CS0649

// What a generated view does, for a type that is described by a text.
internal readonly unsafe struct View<S> : IXView<View<S>>, IXMessage where S : struct, ISample {
    static readonly ISample Sample = default(S);
    static readonly Layout Layout = new Parser(Sample.Type).Message(Sample.Start);
    static readonly ulong Fingerprint = Sample.File == null ? 0 : BitConverter.ToUInt64(Samples.Bytes(Sample.File), 8);

    readonly XCtl* c;
    readonly byte* p;
    readonly uint v;
    View(XCtl* c, byte* place, uint version) { this.c = c; p = place; v = version; }

    internal V Field<V>(string name) where V : struct, IXView<V> =>
        default(V).At(c, p + Layout.Fields.Single(field => field.name == name).offset, v);
    // As the text files spell it.
    public override string ToString() {
        var reading = new Reading(Layout, c, p, v);
        default(S).Read(reading);
        return reading.Text;
    }

    View<S> IXView<View<S>>.At(XCtl* c, byte* place, uint version) => new View<S>(c, place, version);
    int IXView<View<S>>.Stride => Layout.Size;
    int IXView<View<S>>.Align => Layout.Align;
    XTypeRef IXView<View<S>>.Type => Layout.Type;
    string IXMessage.Name => Layout.Name;
    ulong IXMessage.Fingerprint => Fingerprint;
    bool IXMessage.ToPlayers => Sample.ToPlayers;
}

// Reads the fields of a record one after the other.
internal sealed unsafe class Reading {
    readonly Layout layout;
    readonly XCtl* c;
    readonly byte* p;
    readonly uint v;
    readonly List<string> fields = new List<string>();
    internal Reading(Layout layout, XCtl* c, byte* place, uint version) { this.layout = layout; this.c = c; p = place; v = version; }

    byte* Next => p + layout.Fields[fields.Count].offset;
    Reading Add(string content) {
        fields.Add(layout.Fields[fields.Count].name + " " + content);
        return this;
    }
    internal Reading Value<T>() where T : unmanaged => Add(Show.Any(*(T*)XCtl.Read(c, Next, v)));
    internal Reading View<V>() where V : struct, IXView<V> => Add(Show.Any(default(V).At(c, Next, v)));
    internal Reading Array<T>(int count) where T : unmanaged => Add(Show.List(new XArray<T>(c, Next, v, count).Span.ToArray()));
    internal Reading ArrayOf<V>(int count) where V : struct, IXView<V> {
        var elements = new List<V>();
        foreach (V element in new XArrayOf<V>(c, Next, v, count)) elements.Add(element);
        return Add(Show.List(elements));
    }
    internal Reading Spare(int bytes) => Add(Show.Hex(new ReadOnlySpan<byte>(XCtl.Read(c, Next, v), bytes).ToArray()));
    internal Reading NotForUs() => Add("-");

    internal string Text {
        get {
            Test.Require(fields.Count == layout.Fields.Length, "a field is not read");
            return "{" + string.Join(", ", fields) + "}";
        }
    }
}

// Content as the text files spell it.
internal static class Show {
    internal static string Hex(byte[] bytes) => Convert.ToHexString(bytes).ToLowerInvariant();
    internal static string List<T>(IEnumerable<T> elements) => "[" + string.Join(", ", elements.Select(e => Any(e))) + "]";
    static string Text(string text) =>
        "\"" + Regex.Replace(text, "[\0-\x1f\"\\\\]", found => "\\x" + ((int)found.Value[0]).ToString("x2")) + "\"";

    internal static string Any(object x) => x switch {
        XBool value => value ? "1" : "0",
        float value => Hex(BitConverter.GetBytes(value)),
        double value => Hex(BitConverter.GetBytes(value)),
        Enum value => value.ToString("D"),
        XString text => Text(text.ToString()),
        XKeyString text => Text(text.ToString()),
        XOptional<ushort> value => Optional(value),
        XOptional<uint> value => Optional(value),
        XOptional<float> value => Optional(value),
        XOptional<double> value => Optional(value),
        XOptionalOf<XString> value => OptionalOf(value),
        XOptionalOf<XVector<byte>> value => OptionalOf(value),
        XOptionalOf<View<Part>> value => OptionalOf(value),
        XVector<byte> list => Vector(list),
        XVector<ushort> list => Vector(list),
        XVector<uint> list => Vector(list),
        XVector<ulong> list => Vector(list),
        XVector<double> list => Vector(list),
        XVector<XBool> list => Vector(list),
        XVector<Key> list => Vector(list),
        XVector<Gap> list => Vector(list),
        XVector<Stats1> list => Vector(list),
        XVector<Stats2> list => Vector(list),
        XVectorOf<XString> list => VectorOf(list),
        XVectorOf<XVector<uint>> list => VectorOf(list),
        XVectorOf<View<Part>> list => VectorOf(list),
        XMap<uint, int> map => Map(map),
        XMap<short, long> map => Map(map),
        XMapOf<byte, XString> map => MapOf(map),
        XMapOf<short, XString> map => MapOf(map),
        XMapOf<Level, XString> map => MapOf(map),
        XMapOf<ulong, XVector<double>> map => MapOf(map),
        XMapOf<byte, XStringMapOf<XVector<ushort>>> map => MapOf(map),
        XStringMapOf<XVector<ushort>> map => StringMapOf(map),
        XStringMapOf<View<Part>> map => StringMapOf(map),
        _ => x.ToString(),
    };
    static string Optional<T>(XOptional<T> x) where T : unmanaged => x.HasValue ? "[" + Any(x.Value) + "]" : "[]";
    static string OptionalOf<V>(XOptionalOf<V> x) where V : struct, IXView<V> => x.HasValue ? "[" + Any(x.Value) + "]" : "[]";
    static string Vector<T>(XVector<T> list) where T : unmanaged => List(list.Span.ToArray());
    static string VectorOf<V>(XVectorOf<V> list) where V : struct, IXView<V> {
        var elements = new List<V>();
        foreach (V element in list) elements.Add(element);
        return List(elements);
    }
    // Each entry as the walk finds it, and again with its key.
    static string Entry<V>(object key, V value, bool found, V again) {
        string text = Any(value);
        Test.Require(found && Any(again) == text, "the key " + Any(key));
        return Any(key) + ": " + text;
    }
    static string Map<K, T>(XMap<K, T> map) where K : unmanaged where T : unmanaged {
        var entries = new List<string>();
        foreach (var (key, value) in map) entries.Add(Entry(key, value, map.TryGetValue(key, out T again), again));
        return "<" + string.Join(", ", entries) + ">";
    }
    static string MapOf<K, V>(XMapOf<K, V> map) where K : unmanaged where V : struct, IXView<V> {
        var entries = new List<string>();
        foreach (var (key, value) in map) entries.Add(Entry(key, value, map.TryGetValue(key, out V again), again));
        return "<" + string.Join(", ", entries) + ">";
    }
    static string StringMapOf<V>(XStringMapOf<V> map) where V : struct, IXView<V> {
        var entries = new List<string>();
        foreach (var (key, value) in map) entries.Add(Entry(key, value, map.TryGetValue(key.Utf8, out V again), again));
        return "<" + string.Join(", ", entries) + ">";
    }
}

// ---------------------------------------------------------------- the texts of types

internal sealed class Layout {
    internal string Name;                                       // of a message
    internal XTypeRef Type;
    internal int Size, Align;
    internal (string name, int offset, XTypeRef type)[] Fields;   // of a record
    internal Layout(XTypeRef type, int size, int align) { Type = type; Size = size; Align = align; }
}

// Describes a type to the library from a text like "sample.Hero {name string, bag [{id u32, count u16}], spare spare8}", with
// the layout that docs/rewrite/FORMAT.md defines.
internal sealed class Parser {
    readonly string text;
    int at;
    internal Parser(string text) { this.text = text; }

    internal Layout Message((int, byte)[] start) {
        string name = text[0] == '{' ? null : Word();
        Skip(name == null ? "" : " ");
        Layout layout = Next(start);
        layout.Name = name;
        Test.Require(at == text.Length, "a type that ends with " + text.Substring(at));
        return layout;
    }

    bool Take(string what) {
        bool found = string.CompareOrdinal(text, at, what, 0, what.Length) == 0;
        if (found) at += what.Length;
        return found;
    }
    void Skip(string what) => Test.Require(Take(what), "no '" + what + "' at " + at + " in " + text);
    string Word() {
        int start = at;
        while (at < text.Length && (char.IsLetterOrDigit(text[at]) || text[at] == '_' || text[at] == '.')) ++at;
        return text.Substring(start, at - start);
    }

    static int Up(int size, int align) => (size + align - 1) & -align;
    static Layout Head(XTypeRef type) => new Layout(type, 12, 4);

    Layout Next((int, byte)[] start = null) {
        if (Take("{")) return Record(start);
        if (Take("[")) {
            Layout element = Next();
            Skip("]");
            return Head(XT.Vector(element.Type));
        }
        if (Take("<")) {
            Layout key = Next();
            Skip(" ");
            Layout value = Next();
            Skip(">");
            return Head(XT.Map(key.Type, value.Type));
        }
        if (Take("?")) {
            Layout value = Next();
            return new Layout(XT.Optional(value.Type), Up(value.Size + 1, value.Align), value.Align);
        }
        string word = Word();
        if (Take("*")) {
            int count = int.Parse(word);
            Layout element = Next();
            return new Layout(XT.Array(element.Type, count), count * element.Size, element.Align);
        }
        if (word.StartsWith("spare")) {
            int bytes = int.Parse(word.Substring(5));
            return new Layout(XT.Spare(bytes), bytes, 1);
        }
        return word switch {
            "u8" => new Layout(XT.U8, 1, 1),
            "i8" => new Layout(XT.I8, 1, 1),
            "u16" => new Layout(XT.U16, 2, 2),
            "i16" => new Layout(XT.I16, 2, 2),
            "u32" => new Layout(XT.U32, 4, 4),
            "i32" => new Layout(XT.I32, 4, 4),
            "u64" => new Layout(XT.U64, 8, 8),
            "i64" => new Layout(XT.I64, 8, 8),
            "f32" => new Layout(XT.F32, 4, 4),
            "f64" => new Layout(XT.F64, 8, 8),
            "bool" => new Layout(XT.Bool, 1, 1),
            "char" => new Layout(XT.Char, 1, 1),
            "enum_u8" => new Layout(XT.Enum<byte>(), 1, 1),
            "enum_i32" => new Layout(XT.Enum<int>(), 4, 4),
            "string" => Head(XT.String),
            _ => throw new FormatException("no type: " + word),
        };
    }
    Layout Record((int, byte)[] start) {
        var fields = new List<(string, int, XTypeRef)>();
        int size = 0, align = 1;
        do {
            string name = Word();
            Skip(" ");
            Layout field = Next();
            size = Up(size, field.Align);
            align = Math.Max(align, field.Align);
            fields.Add((name, size, field.Type));
            size += field.Size;
        } while (Take(", "));
        Skip("}");
        size = Up(size, align);
        XTypeRef before = Take(" from ") ? Next().Type : default;
        return new Layout(XT.Record(size, align, start, before, fields.ToArray()), size, align) { Fields = fields.ToArray() };
    }
}
