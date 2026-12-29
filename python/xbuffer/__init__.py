"""XBuffer in Python: reads and changes the messages of C++ programs where they lie, without a serialization step.

    import xbuffer
    import messages                         # written by xbuffer/ext/python.hpp from the C++ types

    world = messages.World()
    world.root.tick += 1
    unit = world.root.units.add()
    unit.hp, unit.name = 80, "Archer"
    world.root.units.numpy()["hp"] += 1     # all units at once, in the memory of the message
    send(world.borrow())

python/README.md is the guide.
"""
from ._buffer import Buffer, check_hello, enable_checks, hello
from ._containers import Array, List, Map
from ._native import Error, OverLimit
from ._types import to_python
from .declare import Record

__all__ = ["Array", "Buffer", "Error", "List", "Map", "OverLimit", "Record", "check_hello", "enable_checks", "hello", "to_python"]
