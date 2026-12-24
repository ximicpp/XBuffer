using System;
using System.Globalization;
using System.IO;
using Game;
using XBufferNet;

// The tests of the C# version, all against the C++ library (native/peer.cpp).
//   dotnet run -c Release [-- seeds damaged-messages]
internal static class Program {
    static int Main(string[] args) {
        int seeds = args.Length > 0 ? int.Parse(args[0], CultureInfo.InvariantCulture) : 100;
        int damaged = args.Length > 1 ? int.Parse(args[1], CultureInfo.InvariantCulture) : 200000;
        try {
            Tables();
            Views.Run();
            Loops.Run();
            Changes.Run(Math.Max(1, seeds / 5), 1500);
            Corpora.Run(Path.Combine(AppContext.BaseDirectory, "corpus"));
            Differential.Run(seeds, 4500);
            Differential.RunDamaged(damaged);
            return 0;
        } catch (Exception e) {
            Console.WriteLine("FAILED " + e);
            return 1;
        }
    }

    // Building a type table compares the C# layouts with the C++ ones.
    static void Tables() {
        Table<Kitchen>();
        Table<Profile>();
        Table<Tick>();
        Table<WorldView>();
        Table<MoveOrder>();
        Table<PlayerState>();
        Console.WriteLine("ok  layouts");
    }
    static void Table<V>() where V : struct, IXView<V> => _ = default(V).Type;
}
