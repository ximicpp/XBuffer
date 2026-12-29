using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using Game;
using XBufferNet;

// The tests of the C# version, most of them against the C++ library (native/peer.cpp).
//   dotnet run -c Release [-- seeds damaged-messages]
internal static class Program {
    static int Main(string[] args) {
        if (args.Length == 1 && args[0] == EndedReference) return WriteThroughEndedReference();
        if (args.Length == 1 && args[0] == WrittenReceiver) return WriteIntoReceiver();
        int seeds = args.Length > 0 ? int.Parse(args[0], CultureInfo.InvariantCulture) : 200;
        int damaged = args.Length > 1 ? int.Parse(args[1], CultureInfo.InvariantCulture) : 100000;
        try {
            Messages();
            Frozen.Samples.Run();
            Use.Run();
            IsFound(EndedReference, "through a reference that had ended");
            IsFound(WrittenReceiver, "into a buffer that receives deltas");
            foreach (bool checks in new[] { false, true }) {
                XChecks.Enabled = checks;
                Differential.Run(seeds / 2, 400);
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
    static void Make<R>() where R : unmanaged, IXView<R>, IXMessage => new XBuffer<R>().Dispose();

    // Nothing looks at a `ref` that was taken before its element moved. With XChecks the memory that it writes to is looked at
    // later, and that ends the program: another one, which this one starts.
    const string EndedReference = "ended-reference";
    static int WriteThroughEndedReference() {
        XChecks.Enabled = true;
        using var buffer = new XBuffer<Kitchen>();
        var heroes = buffer.Root.heroes;
        ref uint id = ref heroes.Add().id;
        while (heroes.Count < 100) heroes.Add();
        id = 7;
        _ = buffer.Borrow();
        return 0;
    }
    // The same for a program that writes where only frames may.
    const string WrittenReceiver = "written-receiver";
    static int WriteIntoReceiver() {
        XChecks.Enabled = true;
        using var source = new XBuffer<Tick>();
        using var target = new XBuffer<Tick>();
        using var sender = new XDeltaSender<Tick>();
        var receiver = new XDeltaReceiver<Tick>();
        for (int round = 0; round < 2; ++round) {
            if (receiver.Apply(target, sender.Next(source).Bytes, 1000) != XError.Ok) return 0;
            target.Root.frame = 7;
        }
        return 0;
    }
    static void IsFound(string mistake, string message) {
        string program = Environment.ProcessPath, assembly = Environment.GetCommandLineArgs()[0];
        var start = new ProcessStartInfo(program) { RedirectStandardError = true };
        if (Path.GetFileNameWithoutExtension(program) == "dotnet") start.ArgumentList.Add(assembly);
        start.ArgumentList.Add(mistake);
        using var other = Process.Start(start);
        string said = other.StandardError.ReadToEnd();
        other.WaitForExit();
        Test.Doing = mistake;
        Test.Require(other.ExitCode != 0 && said.Contains(message), said);
        Console.WriteLine("ok  XChecks and: " + mistake);
    }
}
