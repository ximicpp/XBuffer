using System;
using Game;
using XBufferNet;

// Every type table: building one compares the C# layouts with the C++ ones.
static void Table<V>() where V : struct, IXView<V> {
    _ = default(V).Type;
    Console.WriteLine("ok  " + typeof(V).Name);
}
Table<Kitchen>();
Table<Profile>();
Table<Tick>();
Table<WorldView>();
Table<MoveOrder>();
Table<PlayerState>();
