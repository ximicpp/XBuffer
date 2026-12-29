using System;
using System.Globalization;
using Game;
using XBufferNet;

// The tests of the C# version, most of them against the C++ library (native/peer.cpp).
//   dotnet run -c Release [-- seeds damaged-messages]
internal static class Program {
    static int Main(string[] args) {
        int seeds = args.Length > 0 ? int.Parse(args[0], CultureInfo.InvariantCulture) : 200;
        int damaged = args.Length > 1 ? int.Parse(args[1], CultureInfo.InvariantCulture) : 100000;
        try {
            Messages();
            Frozen.Samples.Run();
            Use.Run();
            Shared.Rules();
            foreach (bool checks in new[] { false, true }) {
                XChecks.Enabled = checks;
                Differential.Run(seeds / 2, 400);
                Shared.Run(seeds / 2, 400);
            }
            Differential.RunDamaged(damaged);
            return 0;
        } catch (Exception e) {
            Console.WriteLine("FAILED " + e);
            return 1;
        }
    }

    // Making a buffer compares the layouts and the fingerprint of C# with those of C++.
    static void Messages() {
        Make<Kitchen>();
        Make<Profile>();
        Make<Report>();
        Make<Tick>();
        Make<WorldView>();
        Make<MoveOrder>();
        Console.WriteLine("ok  layouts and fingerprints");
    }
    static void Make<R>() where R : struct, IXView<R>, IXMessage => new XBuffer<R>().Dispose();
}
