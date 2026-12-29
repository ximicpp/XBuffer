using System;
using System.Runtime.InteropServices;
using Game;
using XBufferNet;

// A game whose rules are in C#, on top of a C++ library that holds the world (game.cpp). Both read and change the same memory:
// no copy, no message between them.
//   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_example_game
//   dotnet run --project csharp/examples/shared
IntPtr game = Cpp.game_new();
using (var world = XBuffer<WorldView>.Attach(Cpp.game_world(game))) {
    // C# adds units.
    world.Edit(w => {
        foreach (string name in new[] { "Archer", "Knight of the northern gate", "Scout" }) {
            Unit unit = w.units.Add();
            unit.id = (uint)w.units.Count;
            unit.name.Set(name);
        }
    });

    // C++ moves them, and C# sees it at once. Its views from before end, as with an Edit.
    Cpp.game_move(game, 10, 5);
    Show("moved by C++");

    // Many changes of both sides are one change if they are in one Edit.
    world.Edit(w => {
        for (int turn = 0; turn < 3; ++turn) {
            Cpp.game_move(game, 1, 0);
            Unit scout = w.units[2];
            if (scout.x > 11) scout.Hit(60);        // a trap
        }
        w.units.RemoveAll(unit => unit.hp <= 0);
    });
    Show("three turns later");

    // C++ sends what both have changed.
    Console.WriteLine("a frame for the clients: " + Frame() + " bytes");
    world.Edit(w => w.units[0].Hit(30));
    Console.WriteLine("and the next one: " + Frame() + " bytes");

    void Show(string what) {
        WorldView now = world.Root;
        Console.WriteLine(what + ", tick " + now.tick);
        foreach (Unit unit in now.units) Console.WriteLine("  " + unit.name + " at " + unit.x + "," + unit.y + ", " + unit.hp + " hp");
    }
    int Frame() {
        Cpp.game_frame(game, out int bytes);
        return bytes;
    }
}
Cpp.game_free(game);

static class Rules {
    internal static void Hit(this Unit unit, int damage) => unit.hp = Math.Max(0, unit.hp - damage);
}
static class Cpp {
    const string Library = "xbuffer_example_game";
    [DllImport(Library)] internal static extern IntPtr game_new();
    [DllImport(Library)] internal static extern void game_free(IntPtr game);
    [DllImport(Library)] internal static extern IntPtr game_world(IntPtr game);
    [DllImport(Library)] internal static extern void game_move(IntPtr game, int dx, int dy);
    [DllImport(Library)] internal static extern IntPtr game_frame(IntPtr game, out int bytes);
}
