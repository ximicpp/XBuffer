using System;
using System.Runtime.InteropServices;
using Game;
using XBufferNet;

// A game whose rules are in C#, on top of a C++ library that holds the world (game.cpp). Both read and change the same memory:
// no copy, no message between them.
//   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_example_game
//   dotnet run --project csharp/examples/shared
nint game = Cpp.game_new();
using (var world = XBuffer<WorldView>.Attach(Cpp.game_world(game))) {
    // C# adds units.
    WorldView w = world.Root;
    foreach (string name in new[] { "Archer", "Knight of the northern gate", "Scout" }) {
        Unit unit = w.units.Add();                      // hp is 100, as in C++
        unit.id = (uint)w.units.Count;
        unit.name.Set(name);
    }

    // C++ moves them, and C# sees it at once.
    Cpp.game_move(game, 10, 5);
    Show("moved by C++");

    // The two take turns, also in the middle of a function. A view of C# goes on as long as C++ does not take away what it shows.
    Unit scout = w.units[2];
    for (int turn = 0; turn < 3; ++turn) {
        Cpp.game_move(game, 1, 0);
        if (scout.x > 11) scout.hp -= 60;               // a trap
    }
    w.units.RemoveAll(unit => unit.hp <= 0);
    Show("three turns later");

    // C++ sends what both have changed. A call for the whole message ends the views, so the next round takes Root again.
    Cpp.game_frame(game, out int bytes);
    Console.WriteLine("a frame for the clients: " + bytes + " bytes");
    world.Root.units[0].hp -= 30;
    Show("the next round");

    void Show(string what) {
        WorldView now = world.Root;
        Console.WriteLine(what + ", tick " + now.tick);
        foreach (Unit unit in now.units) Console.WriteLine("  " + unit.name + " at " + unit.x + "," + unit.y + ", " + unit.hp + " hp");
    }
}
Cpp.game_free(game);

static class Cpp {
    const string Library = "xbuffer_example_game";
    [DllImport(Library)] internal static extern nint game_new();
    [DllImport(Library)] internal static extern void game_free(nint game);
    [DllImport(Library)] internal static extern nint game_world(nint game);
    [DllImport(Library)] internal static extern void game_move(nint game, int dx, int dy);
    [DllImport(Library)] internal static extern nint game_frame(nint game, out int bytes);
}
