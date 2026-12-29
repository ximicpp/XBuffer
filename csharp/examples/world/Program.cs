using System;
using Game;
using XBufferNet;

// A server and a client that share the messages of protocol.hpp. Here both are C# and in one program; the bytes are the same when
// one of them is C++.
//   dotnet run
const int Limit = 1 << 20;      // no message of this game is larger

// ---- The server: a world, and what it sends ----------------------------------------------------------------------------------
using var world = new XBuffer<WorldView>();
using var sender = new XDeltaSender<WorldView>();       // knows what the client has
foreach (string name in new[] { "Archer", "Knight of the northern gate" }) {
    Unit unit = world.Root.units.Add();                 // hp is 100, as in C++
    unit.id = (uint)world.Root.units.Count;
    unit.name.Set(name);
}
byte[] first = sender.Next(world).Bytes.ToArray();      // the first frame is the whole world

// Two hits, each of which counts as a whole or not at all: the first one, for more hp than the unit has, is undone.
foreach (int damage in new[] { 130, 30 }) {
    bool isHit = world.Transact(damage, static (w, damage) => {
        w.tick += 1;
        w.units[1].hp -= damage;                        // fields are references: the message changes where it lies
        return w.units[1].hp >= 0;
    });
    Console.WriteLine("a hit of " + damage + ": " + (isHit ? "it counts" : "undone"));
}
byte[] second = sender.Next(world).Bytes.ToArray();     // only what has changed
Console.WriteLine("the whole world " + first.Length + " bytes, the change " + second.Length);

// ---- The client: receives it and shows it ------------------------------------------------------------------------------------
using var view = new XBuffer<WorldView>();
var receiver = new XDeltaReceiver<WorldView>();         // deltas are for links that are trusted; without them: XReceiver, as below
foreach (byte[] frame in new[] { first, second }) {
    if (receiver.Apply(view, frame, Limit) != XError.Ok) return 1;
    WorldView now = view.Root;                          // valid until the next frame
    foreach (Unit unit in now.units) Console.WriteLine("tick " + now.tick + ": " + unit.name + ", " + unit.hp + " hp");
}

// ---- The client orders a move, the server reads it ---------------------------------------------------------------------------
using var order = new XBuffer<MoveOrder>();
order.Root.unit_id = 2;
order.Root.waypoints.Assign(stackalloc int[] { 10, 10, 20, 15 });
byte[] sent = order.Pack().ToArray();

var fromClients = new XReceiver(XLink.Untrusted, 4096);         // every byte is checked: anything may arrive
using var received = new XBuffer<MoveOrder>();
if (fromClients.Load(received, sent) != XError.Ok) return 1;
Console.WriteLine("unit " + received.Root.unit_id + " moves over " + received.Root.waypoints.Count / 2 + " points");
return 0;
