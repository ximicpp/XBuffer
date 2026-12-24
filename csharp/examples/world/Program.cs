using System;
using Game;
using XBufferNet;

// A server and a client that share the messages of examples/game_protocol.hpp.
// Here both are C# and in one program; the bytes are the same when one of them
// is C++ (examples/server_to_client.cpp).
//   dotnet run

// ---- The server: a world, and what it sends -----------------------------------
using var world = XBuffer<WorldView>.Create();
using var stream = new XDeltaBaseline();        // what the clients have so far
var state = world.Root;
foreach (string name in new[] { "Archer", "Knight of the northern gate" }) {
    Unit unit = state.units.Add();              // a view: it follows its unit
    unit.id = (uint)state.units.Count;
    unit.hp = 100;
    unit.name.Set(name);
}
byte[] first = world.SaveDelta(stream).ToArray();       // the first delta is the whole world

// ---- The client: receives it and shows it -------------------------------------
using var view = new XBuffer<WorldView>(XLink.FromServer);      // one for all messages of the stream
Receive(first);

// The server changes one unit and sends only that.
state.tick = 1;
state.units[1].Hit(30);
byte[] second = world.SaveDelta(stream).ToArray();
Console.WriteLine("whole world " + first.Length + " bytes, the change " + second.Length);
Receive(second);

// ---- The client orders a move, the server reads it ----------------------------
using var order = XBuffer<MoveOrder>.Create();
var move = order.Root;
move.unit_id = 2;
move.waypoints.Assign(stackalloc int[] { 10, 10, 20, 15 });
byte[] sent = order.Wire.ToArray();

using var received = new XBuffer<MoveOrder>(XLink.FromClient);  // the full check: anything may arrive
if (received.Load(sent) != XError.Ok) return 1;
Console.WriteLine("unit " + received.Root.unit_id + " moves over " + received.Root.waypoints.Count / 2 + " points");
return 0;

void Receive(byte[] delta) {
    XError error = view.ApplyDelta(delta);
    if (error != XError.Ok) throw new InvalidOperationException("refused: " + error);
    var world = view.Root;
    foreach (int i in view.Changed(world.units))        // the first time all, then those that changed
        Console.WriteLine("tick " + world.tick + ": " + world.units[i].name + ", " + world.units[i].hp + " hp");
    view.ClearChanges();
}

static class Rules {
    // A view is passed by value; what it changes is in the buffer.
    internal static void Hit(this Unit unit, int damage) => unit.hp = Math.Max(0, unit.hp - damage);
}
