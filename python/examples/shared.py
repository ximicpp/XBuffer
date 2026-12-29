"""Python on top of a C++ library that holds the world (csharp/examples/shared/game.cpp). Both read and change the same memory: no
copy, no message between them.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --target xbuffer_example_game
    PYTHONPATH=python XBUFFER_CORE=build/csharp/examples/lib/libxbuffer_core.so python3 python/examples/shared.py \\
        build/csharp/examples/lib/libxbuffer_example_game.so
"""
import ctypes
import sys

from messages import WorldView

cpp = ctypes.PyDLL(sys.argv[1])         # PyDLL: no other thread of Python runs while C++ changes the world
cpp.game_new.restype = cpp.game_world.restype = ctypes.c_void_p
cpp.game_world.argtypes = cpp.game_free.argtypes = [ctypes.c_void_p]
cpp.game_move.argtypes = [ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32]
cpp.game_frame.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int32)]


def show(what):
    now = world.root
    print(f"{what}, tick {now.tick}")
    for unit in now.units:
        print(f"  {unit.name} at {unit.x},{unit.y}, {unit.hp} hp")


game = cpp.game_new()
with WorldView.attach(cpp.game_world(game)) as world:
    units = world.root.units
    for name in "Archer", "Knight of the northern gate", "Scout":       # Python adds units
        units.append({"id": len(units) + 1, "name": name})

    cpp.game_move(game, 10, 5)                                          # C++ moves them, and Python sees it at once
    show("moved by C++")

    # The two take turns. A view of Python goes on as long as C++ does not take away what it shows.
    scout = units[2]
    for _ in range(3):
        cpp.game_move(game, 1, 0)
        if scout.x > 11:
            scout.hp -= 60                                              # a trap
    units.remove_if(lambda unit: unit.hp <= 0)
    show("three turns later")

    # C++ sends what both have changed. A call for the whole message ends the views, so the next round takes root again.
    size = ctypes.c_int32()
    cpp.game_frame(game, size)
    print(f"a frame for the clients: {size.value} bytes")
    world.root.units[0].hp -= 30
    show("the next round")
cpp.game_free(game)
