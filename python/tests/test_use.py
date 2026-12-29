"""What a program does with the package, and what it is told when it makes a mistake."""
import copy
import gc
import random
import struct
import unittest

import xbuffer
from xbuffer import to_python

import peer
from kitchen import Kitchen, Level, Mode, Profile, Region, Report, Tick, WorldView

try:
    import numpy
except ImportError:
    numpy = None

HERO = {"id": 0, "alive": True, "initials": [0, 0, 0], "name": "", "bag": [], "power": 1.5, "marks": [0, 0, 9, 0]}
ITEM = {"id": 0, "count": 1, "locked": False, "star": 0, "price": None, "last": None, "mark": {"kind": 7, "is_": 0, "more": 0}}


class Values(unittest.TestCase):
    def setUp(self):
        self.buffer = Kitchen()
        self.k = self.buffer.root

    def test_new_message(self):
        self.assertEqual(self.k.i32, -5)        # as C++ starts it
        self.assertEqual(self.k.hero, HERO)
        self.assertEqual(self.k.item, ITEM)
        self.assertEqual(xbuffer.to_python(self.k)["quests"], {})
        self.assertEqual(peer.digest(self.k), peer.Peer().digest())

    def test_numbers(self):
        k = self.k
        for name, low, high in (("i8", -128, 127), ("u8", 0, 255), ("i16", -2 ** 15, 2 ** 15 - 1), ("u16", 0, 2 ** 16 - 1),
                                ("i32", -2 ** 31, 2 ** 31 - 1), ("u32", 0, 2 ** 32 - 1), ("i64", -2 ** 63, 2 ** 63 - 1),
                                ("u64", 0, 2 ** 64 - 1), ("letter", 0, 255), ("raw", 0, 255)):
            for value in low, high, 1:
                setattr(k, name, value)
                self.assertEqual(getattr(k, name), value)
            for value in low - 1, high + 1:
                self.assertRaises(OverflowError, setattr, k, name, value)
            for value in 1.5, "1", None:
                self.assertRaises(TypeError, setattr, k, name, value)
            self.assertEqual(getattr(k, name), 1)
        self.assertRaises(TypeError, k.scores.append, 1.5)
        self.assertRaises(TypeError, k.quests.__setitem__, 1, "1")
        self.assertRaises(OverflowError, k.scores.append, 2 ** 31)
        self.assertRaises(OverflowError, k.scores.extend, [1, 2 ** 31])
        self.assertRaises(OverflowError, setattr, k, "maybe", 2 ** 31)
        self.assertRaises(OverflowError, k.quests.__setitem__, -1, 5)
        self.assertEqual((len(k.scores), k.maybe, len(k.quests)), (0, None, 0))
        k.f64, k.f32 = 0.1, 0.1
        self.assertEqual((k.f64, k.f32), (0.1, struct.unpack("f", struct.pack("f", 0.1))[0]))
        k.f64 = 3
        self.assertIs(type(k.f64), float)
        k.flag = []
        self.assertIs(k.flag, False)

    def test_enums(self):
        k = self.k
        k.mode, k.region, k.level = Mode.dead, Region.west, -5
        self.assertIs(k.mode, Mode.dead)
        self.assertIs(k.level, Level.low)
        k.mode = 9                              # a member of a later version
        self.assertEqual((k.mode, type(k.mode)), (9, int))
        k.modes = [Mode.run, 2, 9]
        self.assertEqual(list(k.modes), [Mode.run, Mode.attack, 9])
        k.by_level = {Level.high: {}, -5: {"id": 1}}
        self.assertEqual(list(k.by_level), [Level.low, Level.high])

    def test_texts(self):
        k = self.k
        for text in "", "short", "7 bytes", "8 bytes.", "x" * 1000, "\0a\0", "Bogensch\xfctze", "\u5f13\u7bad\u624b", "\U0001f3f9":
            k.title = text
            self.assertEqual(k.title, text)
            k.lines.append(text)
            k.aliases[text] = text
        self.assertEqual(sorted(k.lines), sorted(k.aliases.values()))
        self.assertEqual([key.encode() for key in k.aliases], sorted(key.encode() for key in k.aliases))
        k.title = b"\xff not UTF-8"             # as C++ can write it
        self.assertEqual(k.title.encode("utf-8", "surrogateescape"), b"\xff not UTF-8")
        k.tags[1] = k.title
        self.assertEqual(k.tags, ["", k.title])
        self.assertRaises(TypeError, setattr, k, "title", 5)
        self.assertRaises(TypeError, k.lines.append, None)
        self.assertRaises(TypeError, setattr, k, "maybe_name", 5)
        self.assertIsNone(k.maybe_name)

    def test_records(self):
        k = self.k
        k.hero = {"id": 5, "name": "Ada", "bag": [{"id": 1}, {"id": 2, "price": 7}]}
        self.assertEqual(k.hero, HERO | {"id": 5, "name": "Ada", "bag": [ITEM | {"id": 1}, ITEM | {"id": 2, "price": 7}]})
        k.pair[1] = k.hero
        k.hero.bag[0].id = 100                  # a copy, and not the same bag
        self.assertEqual((k.pair[1].bag[0].id, k.pair[0]), (1, HERO))
        k.hero = {}                             # what is not named starts anew
        self.assertEqual(k.hero, HERO)
        k.pair[0], k.hero.name = {"name": k.pair[1].name}, "Bob"
        self.assertEqual([hero.name for hero in k.pair], ["Ada", "Ada"])
        self.assertRaises(KeyError, setattr, k, "hero", {"hp": 1})
        self.assertRaises(TypeError, setattr, k, "hero", 5)
        self.assertRaises(KeyError, setattr, k, "hero", k.item)
        self.assertRaises(KeyError, setattr, k, "hero", Kitchen().root.item)
        self.assertRaises(TypeError, setattr, k, "hero", k.scores)
        self.assertRaises(AttributeError, setattr, k.hero, "hp", 1)
        self.assertRaises(ValueError, setattr, k, "quad", [1, 2])
        other = Kitchen()
        other.root = k
        self.assertEqual(other.root, k)
        other.root = {"title": "new"}
        self.assertEqual((other.root.title, other.root.i32, other.root.hero), ("new", -5, HERO))

    def test_optionals(self):
        k = self.k
        self.assertIsNone(k.maybe_hero)
        k.maybe_hero = {"name": "Ada", "bag": [{}, {"id": 9}]}
        k.maybe_hero.bag[0].last = Mode.run
        k.maybe_hero = k.maybe_hero             # nothing happens
        k.maybe_hero = {"bag": k.maybe_hero.bag, "name": k.maybe_hero.name}
        self.assertEqual(k.maybe_hero, HERO | {"name": "Ada", "bag": [ITEM | {"last": Mode.run}, ITEM | {"id": 9}]})
        k.maybes = [1, None, 0]
        k.maybes[0], k.maybes[2] = None, 7
        self.assertEqual(k.maybes, [None, None, 7])
        k.maybe = 0
        self.assertEqual(k.maybe, 0)
        k.maybe = k.maybe_hero = None
        self.assertEqual((k.maybe, k.maybe_hero), (None, None))

    def test_names_of_python(self):
        self.k.mark.is_ = 5                     # `is` in C++
        self.assertEqual(self.k.mark.is_, 5)

    def test_repr(self):
        k = self.k
        k.scores, k.quests = range(9), {3: 4}
        self.assertEqual(repr(k.scores), "[0, 1, 2, 3, 4, ... 4 more]")
        self.assertEqual(repr(k.quests), "{3: 4}")
        self.assertEqual(repr(k.pos), "Pos(x=0.0, y=0.0)")
        self.assertIn("Kitchen(i8=0, ", repr(k))
        self.buffer.tidy()
        self.assertEqual(repr(k), "<Kitchen that has ended>")

    def test_views_are_not_copied_by_accident(self):
        self.assertRaises(TypeError, copy.copy, self.k.hero)
        self.assertRaises(TypeError, copy.deepcopy, self.k.scores)
        self.assertRaises(TypeError, hash, self.k)
        self.assertEqual(copy.deepcopy(to_python(self.k.hero)), HERO)
        self.assertRaises(TypeError, type(self.k.hero))


class Lists(unittest.TestCase):
    def setUp(self):
        self.buffer = Kitchen()
        self.k = self.buffer.root

    def test_like_a_list(self):
        r, k = random.Random(1), self.k
        for name, value in (("scores", lambda v: v), ("lines", lambda v: "x" * (v % 20) + str(v)),
                            ("maybes", lambda v: v if v % 3 else None), ("triples", lambda v: [v, 0, -v]),
                            ("grid", lambda v: list(range(v % 9))), ("items", lambda v: ITEM | {"id": v})):
            theirs, model = getattr(k, name), []
            for _ in range(400):
                v, at = value(r.randrange(1000)), r.randrange(-12, 12)
                some = slice(*(r.choice((None, r.randrange(-9, 9))) for _ in range(2)), r.choice((None, 1, 2, -1, -3)))
                for one in theirs, model:
                    match at % 8:
                        case 0 | 1: one.append(v)
                        case 2: one.insert(at, v)
                        case 3: one.extend([v, v])
                        case 4: del one[some]
                        case 5:
                            if v in one:
                                one.remove(v)
                        case 6:
                            if one:
                                one[at % len(one) - len(one)] = v
                        case 7:
                            if one:
                                one.pop(at % len(one))
                self.assertEqual(theirs, model)
                self.assertEqual([to_python(x) for x in theirs[some]], model[some])
            for one in theirs, model:
                one.extend([value(1), value(2), value(1)])
            self.assertEqual(([to_python(x) for x in reversed(theirs)], theirs.count(model[0]), theirs.index(model[-1])),
                             (model[::-1], model.count(model[0]), model.index(model[-1])))
            theirs.clear()
            self.assertFalse(theirs)
        for wrong in 0, 5, -1:
            self.assertRaises(IndexError, k.scores.__getitem__, wrong)
            self.assertRaises(IndexError, k.scores.__setitem__, wrong, 1)
            self.assertRaises(IndexError, k.scores.__delitem__, wrong)
        self.assertRaises(IndexError, k.scores.pop)
        self.assertRaises(ValueError, k.scores.remove, 5)
        self.assertRaises(TypeError, k.scores.__getitem__, "1")

    def test_values_of_the_message_itself(self):
        k = self.k
        k.items = [{"id": i, "mark": {"more": i}} for i in range(5)]
        for i in range(60):                     # the list grows, and moves what is copied
            k.items.append(k.items[i])
            k.items.insert(1, k.items[i])
            k.items.insert(len(k.items) - 1, k.items[2])
        self.assertEqual({item.id == item.mark.more for item in k.items}, {True})
        k.items = [k.items[3], {"id": 1, "mark": k.items[4].mark}, k.items[0]]
        self.assertEqual(len(k.items), 3)
        k.items = k.items
        k.items += k.items
        self.assertEqual([item.id for item in k.items], [item.id for item in k.items[:3]] * 2)
        k.heroes = [{"name": "Ada", "bag": k.items}]
        k.heroes.append({"name": "Bob", "bag": k.heroes[0].bag})
        k.heroes[0].bag.append(k.heroes[1].bag[0])
        k.heroes = (hero for hero in k.heroes if hero.name == "Ada")
        self.assertEqual((k.heroes[0].bag[-1], len(k.heroes[0].bag)), (k.items[0], 7))
        k.grid = [[1, 2], [3]]
        k.grid[0], k.grid[1] = to_python(k.grid[1]), to_python(k.grid[0])
        k.grid.append(k.grid[0])
        self.assertEqual(k.grid, [[3], [1, 2], [3]])

    def test_changed_in_a_loop(self):
        k = self.k
        k.items, k.by_id = [{}, {}, {}], {1: {}, 2: {}, 3: {}}
        for item in k.items:
            item.id = 5
        with self.assertRaises(RuntimeError):
            for _ in k.items:
                k.items.add()
        with self.assertRaises(RuntimeError):
            for _ in k.by_id.values():
                del k.by_id[1]
        with self.assertRaises(RuntimeError):
            k.items.remove_if(lambda item: k.items.pop())
        for key in k.by_id:                     # the keys are a list
            del k.by_id[key]
        self.assertEqual((k.by_id, k.items.remove_if(lambda item: item.id == 5)), ({}, 3))

    def test_a_loop_whose_list_gets_other_memory(self):
        # A large list with a piece of memory for itself keeps its handle then. The loop must not go on in the old memory.
        for what in "loose", "by_id":
            buffer = Report()
            values = getattr(buffer.root, what)
            if what == "loose":
                values.resize(9000)
            else:
                values.update((i, {}) for i in range(9000))
            for turn in range(20):
                done = 0
                try:
                    for value in values if what == "loose" else values.values():
                        value.count = done = done + 1
                        if done % 100 == 50:
                            values.reserve(20000 * (turn + 1) + 100 * done)
                except RuntimeError:
                    pass
                self.assertGreaterEqual(done, 50)
                self.assertTrue(all(values[i].count == i + 1 for i in range(done)), (what, turn, done))

    def test_a_value_that_does_not_fit_leaves_nothing(self):
        k = self.k
        k.items, k.by_id = [{"id": 1}], {1: {}}
        for wrong in {"id": "1"}, {"no": 1}, {"mark": {"kind": -1}}, 5:
            self.assertRaises((TypeError, KeyError, OverflowError), k.items.append, wrong)
            self.assertRaises((TypeError, KeyError, OverflowError), k.items.insert, 0, wrong)
            self.assertRaises((TypeError, KeyError, OverflowError), k.by_id.__setitem__, 0, wrong)
        self.assertEqual((k.items, list(k.by_id)), ([ITEM | {"id": 1}], [1]))


class Maps(unittest.TestCase):
    def test_like_a_dict(self):
        r, k = random.Random(2), Kitchen().root
        for name, key, value in (
                ("quests", lambda v: v, lambda v: v), ("weights", lambda v: v % 9, float), ("small", lambda v: v % 100 - 50, str),
                ("cells", lambda v: (v % 5 - 2, v % 7 - 3), lambda v: v), ("stats", lambda v: "k" * (v % 12) + str(v % 9), int),
                ("groups", lambda v: v % 50 - 9, lambda v: [v]), ("by_id", lambda v: v % 40, lambda v: HERO | {"id": v}),
                ("guids", lambda v: v << 50 & 2 ** 64 - 1, lambda v: v % 2 == 0)):
            theirs, model = getattr(k, name), {}
            for _ in range(400):
                at, v = key(r.randrange(1000)), value(r.randrange(1000))
                for one in theirs, model:
                    match r.getrandbits(3) if one is theirs else choice:
                        case choice if choice < 5: one[at] = v
                        case 5: one.pop(at, None)
                        case 6:
                            if at in one:
                                del one[at]
                        case choice: one.update({at: v})
                order = (lambda key: key.encode()) if name == "stats" else None
                self.assertEqual(theirs, model)
                self.assertEqual(list(theirs), sorted(model, key=order))
                self.assertEqual(theirs.get(at, 5), model.get(at, 5))
                self.assertEqual(at in theirs, at in model)
            self.assertEqual({key: to_python(value) for key, value in theirs.items()}, model)
            theirs.clear()
            self.assertEqual((len(theirs), list(theirs.values())), (0, []))
            self.assertRaises(KeyError, theirs.__getitem__, at)
            self.assertRaises(KeyError, theirs.__delitem__, at)
            self.assertRaises(KeyError, theirs.pop, at)

    def test_values(self):
        k = Kitchen().root
        ada = k.by_name.add("Ada")
        ada.id = 5
        self.assertEqual(k.by_name.add("Ada").id, 5)
        for name in "Zoe", "Bob", "Aaron":      # values that have lists stay where they are
            k.by_name[name] = k.by_name["Ada"]
        self.assertEqual((ada.id, {hero.id for hero in k.by_name.values()}), (5, {5}))
        for i in range(50):
            k.cells[i, -i] = i
            k.by_level[Level.high] = {"id": i}
            k.by_level[Level.low] = k.by_level[Level.high]
            k.weights[i] = i
        self.assertEqual((k.cells[49, -49], k.by_level[Level.low].id, len(k.weights)), (49, 49, 50))
        cell = Kitchen().root
        cell.cells = k.cells
        self.assertEqual(cell.cells, k.cells)
        k.maybe_pos = {}
        self.assertRaises(TypeError, k.cells.__getitem__, k.maybe_pos)      # x and y are not int
        self.assertRaises(TypeError, k.cells.__getitem__, 5)
        self.assertRaises(TypeError, k.cells.__getitem__, (1, 2, 3))
        self.assertRaises(TypeError, k.stats.__getitem__, 5)
        self.assertRaises(OverflowError, k.quests.__contains__, -1)
        k.by_name = {name: hero for name, hero in k.by_name.items() if name < "B"}
        self.assertEqual(list(k.by_name), ["Aaron", "Ada"])


class Messages(unittest.TestCase):
    def test_round_trip(self):
        a, b = WorldView(), WorldView()
        a.root.tick = 7
        a.root.units = [{"id": i, "name": f"unit {i}"} for i in range(100)]
        for message in a.pack(), a.borrow(), bytearray(a.pack()), memoryview(a.pack()):
            b.load(message, trusted=True)
            self.assertEqual(a.root, b.root)
        b.load(a.pack())
        self.assertEqual(a.pack(), b.pack())
        self.assertLess(len(a.pack()), a.memory_bytes())
        c = WorldView()
        c.copy_from(a)
        self.assertEqual(c.root, a.root)
        c.clear()
        self.assertEqual(c.root, WorldView().root)
        self.assertRaises(TypeError, c.copy_from, Kitchen())
        with self.assertRaises(xbuffer.Error) as raised:
            c.load(Tick().pack())
        self.assertEqual(raised.exception.code, "wrong_type")
        with self.assertRaises(xbuffer.Error) as raised:
            c.load(a.pack()[:-8])
        self.assertEqual(raised.exception.code, "damaged")
        for nothing in b"", bytearray(), memoryview(b""):
            self.assertRaises(xbuffer.Error, c.load, nothing)

    def test_receiving_without_a_copy(self):
        a, b = WorldView(), WorldView()
        a.root.units = [{"id": 5}] * 50
        message = a.pack()
        self.assertRaises(ValueError, b.commit)
        room = b.prepare(len(message) + 100)
        room[:len(message)] = message
        b.commit(len(message))
        self.assertEqual(a.root, b.root)
        self.assertRaises(ValueError, room.__getitem__, 0)      # it has been taken back
        self.assertRaises(ValueError, b.commit)
        b.prepare(len(message))[:] = message
        b.commit()
        self.assertEqual(a.root, b.root)
        b.prepare(len(message))[:] = bytes(len(message))
        self.assertRaises(xbuffer.Error, b.commit)
        self.assertEqual(b.root, WorldView().root)
        part = b.prepare(64)[8:16]
        self.assertRaises(BufferError, b.commit)
        self.assertRaises(BufferError, b.prepare, 64)
        del part
        self.assertRaises(xbuffer.OverLimit, b.prepare, 1 << 20, limit=1000)

    def test_limits(self):
        a = WorldView(limit=1000)
        a.root.units.resize(100)
        for send in a.borrow, a.pack:
            with self.assertRaises(xbuffer.OverLimit) as raised:
                send()
            b = WorldView()
            b.load(raised.exception.message, trusted=True)
            self.assertEqual(len(b.root.units), 100)
        b = WorldView(limit=1000)
        self.assertRaises(xbuffer.OverLimit, b.load, raised.exception.message)
        b.set_limit(100000)
        b.load(raised.exception.message)
        self.assertRaises(xbuffer.OverLimit, b.load, raised.exception.message, limit=100)
        self.assertEqual(len(b.root.units), 100)

    def test_sizes_that_no_message_has(self):
        a = Kitchen()
        k = a.root
        k.scores, k.quests = [1, 2, 3], {1: 2}
        for count in -1, -2 ** 32, 2 ** 31, 2 ** 32, 2 ** 32 + 1, 2 ** 70:
            for call in k.scores.resize, k.scores.reserve, k.quests.reserve, k.heroes.resize, k.heroes.reserve:
                self.assertRaises(OverflowError, call, count)
        self.assertRaises(OverflowError, k.heroes.resize, 2 ** 31 - 8)      # each has more than one byte
        self.assertRaises(TypeError, k.scores.resize, 1.0)
        self.assertEqual((k.scores, k.quests, k.heroes), ([1, 2, 3], {1: 2}, []))
        wire = a.pack()
        for call in a.reserve, a.prepare, a.set_limit, Kitchen, lambda limit: a.load(wire, limit=limit):
            self.assertRaises(OverflowError, call, -1)
        for size in 2 ** 31, 2 ** 32 + 8, 2 ** 70:      # of which only the lowest bits would fit into the room
            self.assertRaises(xbuffer.OverLimit, a.prepare, size)
            self.assertRaises(xbuffer.OverLimit, a.prepare, size, limit=size)
            self.assertRaises(xbuffer.OverLimit, a.reserve, size)
            b = Kitchen(limit=size)                     # no limit
            b.load(wire, limit=size)
            b.set_limit(size)
            self.assertEqual(b.borrow()[:2], b"XO")
            room = b.prepare(len(wire), limit=size)
            room[:] = wire
            self.assertRaises(xbuffer.Error, b.commit, size)
        self.assertEqual(a.root.scores, [1, 2, 3])

    def test_what_borrow_gives(self):
        a = WorldView()
        a.root.units.add()
        wire = a.borrow()
        self.assertTrue(wire.readonly)
        self.assertEqual(bytes(wire[:2]), b"XO")
        a.root.units.add()                      # changes are allowed again at once
        a.root.units[0] = a.root.units[1]
        a.borrow()
        self.assertRaises(ValueError, wire.__getitem__, 0)      # it has been taken back
        part = a.borrow()[8:16]
        self.assertRaises(BufferError, a.borrow)
        del part
        a.borrow()

    def test_the_handshake(self):
        kinds = Kitchen, Profile, WorldView     # Profile has more fields here than there
        self.assertEqual(xbuffer.check_hello(peer.hello(), *kinds), [])
        self.assertEqual(peer.check_hello(xbuffer.hello(*kinds)), "ok")
        self.assertEqual(xbuffer.check_hello(peer.hello(), Report), [])     # only one of the two knows it
        other = bytearray(peer.hello())
        other[-5] ^= 1                          # in the fingerprint of the last message
        self.assertEqual(xbuffer.check_hello(other, *kinds), ["game.WorldView"])
        self.assertEqual(peer.check_hello(bytes(other)), "wrong_type")
        self.assertRaises(xbuffer.Error, xbuffer.check_hello, b"HTTP/1.1 200 OK", Kitchen)

    def test_closing(self):
        with WorldView() as a:
            world = a.root
        self.assertRaises(ReferenceError, getattr, world, "tick")
        for use in lambda: a.root, a.borrow, a.pack, a.tidy, a.clear, a.size_bytes, lambda: a.load(b"XO"), lambda: a.address:
            self.assertRaises(ValueError, use)
        a.close()
        b = WorldView()
        units = b.root.units
        del b                                   # views keep their message
        gc.collect()
        units.add().name = "still there, with a long name"
        self.assertEqual(units[0].name, "still there, with a long name")

    def test_types_of_records(self):
        self.assertRaises(TypeError, type(WorldView().root.units.add()))    # a Unit is no message
        self.assertRaises(ValueError, WorldView.attach, 0)


class EndOfViews(unittest.TestCase):
    """The rules for references are those of C++."""

    def test_calls_for_the_whole_message(self):
        a = WorldView()
        message = WorldView().pack()
        for call in (a.borrow, a.tidy, a.clear, lambda: a.load(message), lambda: a.reserve(10000), lambda: a.prepare(100),
                     lambda: a.copy_from(WorldView())):
            world, unit = a.root, a.root.units.add()
            units = world.units
            call()
            for use in (lambda: world.tick, lambda: unit.hp, lambda: unit.name, lambda: units[0], lambda: len(units),
                        lambda: setattr(unit, "hp", 1), lambda: setattr(unit, "name", "x"), units.add, units.clear,
                        lambda: units.append({}), lambda: to_python(world), lambda: list(units), lambda: a.root.units.append(unit),
                        lambda: setattr(world, "units", [])):
                self.assertRaises(ReferenceError, use)
        a.pack()
        self.assertEqual(a.root.tick, 0)
        world = a.root
        a.pack(), a.size_bytes(), a.memory_bytes(), a.set_limit(10 ** 6)     # these end nothing
        world.tick = 5

    def test_elements_with_checks(self):
        xbuffer.enable_checks()
        self.addCleanup(xbuffer.enable_checks, False)
        a = Kitchen()
        k = a.root
        k.items = [{"id": i} for i in range(4)]
        k.by_id = {1: {"id": 1}, 2: {}}
        first, last, hero = k.items[0], k.items[3], k.by_id[1]
        del k.items[1]
        self.assertEqual(first.id, 0)
        self.assertRaises(ReferenceError, getattr, last, "id")
        del k.by_id[2]
        self.assertEqual(hero.id, 1)
        del k.by_id[1]
        self.assertRaises(ReferenceError, getattr, hero, "id")
        first = k.items[0]
        k.items.reserve(1000)
        self.assertRaises(ReferenceError, setattr, first, "id", 5)
        self.assertEqual(k.items[0].id, 0)

    def test_checks_of_what_cpp_does(self):
        xbuffer.enable_checks()
        self.addCleanup(xbuffer.enable_checks, False)
        for owner in "python", "C++":
            mine, cpp = peer.shared(owner=owner)
            mine.root.items = [{"id": 7}]
            item = mine.root.items[0]
            cpp.change([(2, 0, 0, 0, b"")])                     # k.item
            self.assertEqual(item.id, 7)
            cpp.change([(26, 0, 0, 0, b"")])                    # removes it
            self.assertRaises(ReferenceError, getattr, item, "id")


class Shared(unittest.TestCase):
    def test_a_message_of_cpp(self):
        cpp = peer.Peer()
        mine = Kitchen.attach(cpp.address)
        cpp.change([(4, 0, 0, 0, b"the title")])
        k = mine.root
        self.assertEqual(k.title, "the title")
        k.quests[5] = 6
        cpp.change([(54, 0, 7, 8, b"")])                        # quests[7] = 8
        self.assertEqual(k.quests, {5: 6, 7: 8})
        self.assertEqual(peer.digest(k), cpp.digest())
        cpp.borrow()
        self.assertRaises(ReferenceError, getattr, k, "title")
        again = Kitchen.attach(cpp.address)                     # as often as one likes
        again.root.title = "x"
        again.close()
        self.assertEqual(mine.root.title, "x")
        k = mine.root
        cpp.close()
        self.assertRaises(ReferenceError, getattr, k, "title")
        self.assertRaises(ValueError, mine.borrow)
        self.assertRaises(ValueError, lambda: mine.root)
        mine.close()

    def test_a_message_of_python(self):
        mine = Kitchen()
        cpp = peer.Peer(address=mine.address)
        cpp.change([(4, 0, 0, 0, b"the title")])
        self.assertEqual(mine.root.title, "the title")
        self.assertRaises(ValueError, peer.Peer, address=WorldView().address)
        with self.assertRaises(xbuffer.Error) as raised:
            WorldView.attach(mine.address)
        self.assertEqual(raised.exception.code, "wrong_type")


@unittest.skipIf(numpy is None, "without NumPy")
class NumPy(unittest.TestCase):
    def setUp(self):
        self.buffer = Kitchen()
        self.k = self.buffer.root

    def test_the_same_memory(self):
        k = self.k
        k.scores = range(10)
        scores = k.scores.numpy()
        scores += 1
        k.scores[0] = 100
        self.assertEqual((scores.dtype, scores[0], list(k.scores)), (numpy.int32, 100, [100, *range(2, 11)]))
        k.shots = [{"id": i, "path": [{"x": i}, {"y": 1}], "mark": {"more": 1}} for i in range(5)]
        shots = k.shots.numpy()
        self.assertEqual(shots["path"]["x"].tolist(), [[i, 0] for i in range(5)])
        self.assertEqual(shots.dtype.itemsize, 64)
        shots["table"][:, 1, 2] = shots["id"]
        shots["seen"][3] = True
        shots["mark"]["is_"] = 4
        shots["star"] = 200
        self.assertEqual([(shot.table[1][2], shot.seen[1], shot.mark, shot.star, shot.count) for shot in k.shots],
                         [(i, i == 3, {"kind": 0, "is_": 4, "more": 1}, 200, 1) for i in range(5)])
        shots[0] = shots[4]                     # a record without containers is a value
        self.assertEqual(k.shots[0], k.shots[4])
        k.quad.numpy()[1:] = 7
        self.assertEqual(k.quad, [0, 7, 7, 7])
        k.path.numpy()["y"] = 2, 3
        self.assertEqual([pos.y for pos in k.path], [2, 3])
        k.modes, k.bits = [Mode.run, Mode.dead], [True, False]
        self.assertEqual((k.modes.numpy().tolist(), k.bits.numpy().tolist()), ([1, 7], [True, False]))
        k.maybes = [1, None, 3]
        maybes = k.maybes.numpy()
        self.assertEqual(maybes["value"][maybes["has"]].tolist(), [1, 3])

    def test_records_with_containers(self):
        k = self.k
        k.heroes = [{"id": i, "name": f"hero number {i}", "bag": [{}] * i} for i in range(6)]
        heroes = k.heroes.numpy()
        self.assertEqual(heroes.dtype.names, ("id", "alive", "initials", "power", "marks"))
        heroes["power"][heroes["id"] > 2] *= 2
        heroes["marks"][:, 1] = 5
        self.assertEqual([hero.power for hero in k.heroes], [1.5, 1.5, 1.5, 3, 3, 3])
        for copy_records in (lambda: heroes.__setitem__(0, heroes[1]), lambda: heroes.__setitem__(slice(2), heroes[2:4]),
                             lambda: heroes[1:3].__setitem__(0, heroes[5])):
            self.assertRaises(TypeError, copy_records)
        for change_all in (heroes.sort, lambda: numpy.copyto(heroes, heroes[::-1]), lambda: heroes.put(0, heroes[1]),
                           lambda: numpy.random.default_rng().shuffle(heroes), lambda: heroes[["id", "power"]].fill(0)):
            self.assertRaises((TypeError, ValueError), change_all)
        self.assertEqual([len(hero.bag) for hero in k.heroes], list(range(6)))
        heroes[::2]["id"] = 7
        heroes["marks"][5] = heroes["marks"][4] + 1
        heroes[1]["id"] = 8
        self.assertEqual([hero.id for hero in k.heroes], [7, 8, 7, 3, 7, 5])
        self.assertEqual(k.heroes[5].marks, [1, 6, 10, 1])
        del heroes
        k.heroes.numpy()["power"] += 1          # leaves no array behind
        self.assertEqual(k.heroes[0].power, 2.5)
        self.buffer.borrow()

    def test_maps(self):
        k = self.k
        k.quests, k.stats, k.cells = {3: 4, 1: 2}, {"b": 1, "a": 2}, {(1, 2): 3}
        keys, values = k.quests.numpy()
        values *= 10
        self.assertEqual((keys.tolist(), k.quests), ([1, 3], {1: 20, 3: 40}))
        self.assertRaises(ValueError, keys.__setitem__, 0, 5)
        keys, values = k.stats.numpy()
        self.assertEqual((keys, values.tolist()), (["a", "b"], [2, 1]))
        self.assertEqual(k.cells.numpy()[0]["y"].tolist(), [2])
        self.assertRaises(TypeError, k.by_id.numpy)

    def test_without_elements(self):
        self.assertEqual((len(self.k.scores.numpy()), len(self.k.quests.numpy()[1])), (0, 0))
        self.buffer.borrow()                    # they use nothing

    def test_what_numpy_does_not_see(self):
        for values in self.k.lines, self.k.grid, self.k.tags:
            self.assertRaises(TypeError, values.numpy)

    def test_memory_in_use(self):
        k, message = self.k, self.buffer.pack()
        k.heroes, k.scores = [{"bag": [{}, {}]}, {}], [1, 2]
        for lend in lambda: k.heroes.numpy(), lambda: k.heroes.numpy()["id"][1:], lambda: k.heroes[1].marks.numpy():
            array = lend()
            for call in (self.buffer.borrow, self.buffer.tidy, self.buffer.clear, lambda: self.buffer.reserve(1),
                         lambda: self.buffer.load(message), self.buffer.close, lambda: self.buffer.prepare(100),
                         k.heroes.add, k.heroes.clear, k.heroes.pop, lambda: k.heroes.reserve(100), lambda: k.heroes.resize(1),
                         lambda: k.heroes.remove_if(lambda hero: True), lambda: setattr(k, "heroes", []),
                         lambda: setattr(self.buffer, "root", {})):
                self.assertRaises(BufferError, call)
            k.scores.append(3)                  # another list
            k.scores = [1, 2]
            k.heroes[0].id = 5
            self.buffer.pack()
            del array
        items = k.heroes[0].bag.numpy()         # memory that would go with its hero
        for call in (lambda: k.heroes.__delitem__(0), lambda: setattr(k.heroes[0], "bag", []),
                     lambda: k.heroes.__setitem__(0, k.heroes[1]), lambda: k.heroes.__setitem__(0, {})):
            self.assertRaises(BufferError, call)
        items["id"] = 8
        k.heroes.add()                          # the bag does not move with its hero
        self.assertEqual([item.id for item in k.heroes[0].bag], [8, 8])
        del items
        k.heroes.clear()
        self.buffer.borrow()


if __name__ == "__main__":
    unittest.main()
