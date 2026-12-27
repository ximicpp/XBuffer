using System;
using Game;
using XBufferNet;

// A server and a client that share the messages of protocol.hpp. Here both are C# and in one program; the bytes are the same when
// one of them is C++.
//   dotnet run
const int Limit = 1 << 20;      // no message of this game is larger

// ---- The server: a world, and what it sends ----------------------------------------------------------------------------------
using var world = new XBuffer<WorldView>();
using var sender = new XDeltaSender<WorldView>();       // knows what the clients have
world.Edit(w => {
    foreach (string name in new[] { "Archer", "Knight of the northern gate" }) {
        Unit unit = w.units.Add();                      // hp is 100, as in C++
        unit.id = (uint)w.units.Count;
        unit.name.Set(name);
    }
});
byte[] first = sender.Next(world).Bytes.ToArray();      // the first frame is the whole world

// ---- The client: receives it and shows it ------------------------------------------------------------------------------------
using var view = new XBuffer<WorldView>();
var receiver = new XDeltaReceiver<WorldView>();
Receive(first);

// The server changes one unit and sends only that.
world.Edit(w => {
    w.tick = 1;
    w.units[1].Hit(30);
});
byte[] second = sender.Next(world).Bytes.ToArray();
Console.WriteLine("whole world " + first.Length + " bytes, the change " + second.Length);
Receive(second);

// ---- The client orders a move, the server reads it ---------------------------------------------------------------------------
using var order = new XBuffer<MoveOrder>();
order.Edit(move => {
    move.unit_id = 2;
    move.waypoints.Assign(stackalloc int[] { 10, 10, 20, 15 });
});
byte[] sent = order.Pack().ToArray();

var fromClients = new XReceiver(XLink.Untrusted, 4096);         // every byte is checked: anything may arrive
using var received = new XBuffer<MoveOrder>();
if (fromClients.Load(received, sent) != XError.Ok) return 1;
Console.WriteLine("unit " + received.Root.unit_id + " moves over " + received.Root.waypoints.Count / 2 + " points");
return 0;

void Receive(byte[] frame) {
    XError error = receiver.Apply(view, frame, Limit);
    if (error != XError.Ok) throw new InvalidOperationException("refused: " + error);
    WorldView now = view.Root;                          // valid until the next frame
    foreach (Unit unit in now.units) Console.WriteLine("tick " + now.tick + ": " + unit.name + ", " + unit.hp + " hp");
}

static class Rules {
    // A view is passed by value; what it changes is in the buffer.
    internal static void Hit(this Unit unit, int damage) => unit.hp = Math.Max(0, unit.hp - damage);
}
