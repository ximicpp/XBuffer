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
        return Run(Path.Combine(AppContext.BaseDirectory, "corpus"), seeds, damaged) ? 0 : 1;
    }

    internal static bool Run(string corpora, int seeds, int damaged) {
        try {
            Tables();
            Views.Run();
            Corpora.Run(corpora);
            Differential.Run(seeds, 4500);
            Differential.RunDamaged(damaged);
            return true;
        } catch (Exception e) {
            Console.WriteLine("FAILED " + e);
            return false;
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
