"""A server and a client that share the messages of csharp/examples/world/protocol.hpp. Here both are Python and in one program;
the bytes are the same when one of them is C++ or C#.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_core
    PYTHONPATH=python XBUFFER_CORE=build/csharp/tests/native/libxbuffer_core.so python3 python/examples/world.py
"""
import xbuffer

from messages import MoveOrder, WorldView

LIMIT = 1 << 20         # no message of this game is larger

# ---- The server: a world, and what it sends
world = WorldView()
for name in "Archer", "Knight of the northern gate":
    unit = world.root.units.add()                       # hp is 100, as in C++
    unit.id = len(world.root.units)
    unit.name = name
first = world.pack()                                    # the smallest form, for players

world.root.tick = 1
world.root.units[1].hp -= 30                            # the message changes where it lies
second = world.pack()

# ---- The client: receives it and shows it
view = WorldView()
for frame in first, second:
    view.load(frame, trusted=True, limit=LIMIT)
    now = view.root                                     # valid until the next frame
    for unit in now.units:
        print(f"tick {now.tick}: {unit.name}, {unit.hp} hp")

# ---- The client orders a move, the server reads it
order = MoveOrder()
order.root = {"unit_id": 2, "waypoints": [10, 10, 20, 15]}
sent = order.pack()

received = MoveOrder()
try:
    received.load(sent, limit=4096)                     # every byte is checked: anything may arrive
except xbuffer.Error as error:
    raise SystemExit(f"refused: {error}")
print(f"unit {received.root.unit_id} moves over {len(received.root.waypoints) // 2} points")

# ---- Many units at once, with NumPy
try:
    import numpy
except ImportError:
    raise SystemExit()
world.root.units = [{"id": i, "x": i * 10, "owner": i % 3} for i in range(1000)]
units = world.root.units.numpy()                        # the memory of the message, not a copy
units["hp"][units["owner"] == 1] -= 10
nearest = numpy.abs(units["x"] - 4242).argmin()
print(f"{(units['hp'] < 100).sum()} units were hit, unit {units['id'][nearest]} is the nearest")
del units                                               # or the message cannot be sent
print(f"{len(world.borrow())} bytes for another server")
