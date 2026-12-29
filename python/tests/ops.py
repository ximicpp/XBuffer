"""Changes of a Kitchen in Python, each the same as the one with its number in csharp/tests/native/peer.cpp."""
from kitchen import Level, Mode, Old, Region

COUNT = 80


def mode_of(v):
    return (Mode.run, Mode.attack, Mode.dead)[v % 3]


def level_of(v):
    return (Level.low, Level.zero, Level.high)[v % 3]


def pos_of(v):
    return {"x": v * 0.5, "y": -v}


def cell_of(v):
    return v % 5 - 2, v % 7 - 3


def shot_of(v):
    return {"id": v, "locked": v % 2 != 0, "star": v % 200, "rolls": (v, v + 1, -v), "path": [{}, pos_of(v)],
            "table": [[0, 0, 0], [0, 0, (v + 0x8000) % 0x10000 - 0x8000]], "mark": {"kind": 7, "is_": v % 99},
            "seen": [False, v % 5 == 0], "code": b"\0\0\0\0" + letter_of(v)}


def letter_of(v):
    return bytes([ord("a") + v % 26])


def i8(v):
    return (v + 0x80) % 0x100 - 0x80


def i16(v):
    return (v + 0x8000) % 0x10000 - 0x8000


def fill_item(item, v):
    item.id = v
    item.locked = v % 2 != 0
    item.star = v % 200
    item.price = v if v % 3 == 0 else None
    item.last = mode_of(v) if v % 4 == 0 else None
    item.mark.is_ = v % 99


def fill_hero(hero, v, text):
    hero.id = v
    hero.alive = v % 2 != 0
    hero.power = v * 0.25
    hero.marks[v & 3] = v % 0x10000
    hero.name = text
    fill_item(hero.bag.add(), v)


def values(k, v):
    k.i8, k.u8, k.i16, k.u16 = i8(v), v % 0x100, i16(v), v % 0x10000
    k.i32, k.u32, k.i64, k.u64 = v, v * 3, v * -5, v << 40
    k.f32, k.f64 = v * 0.5, v * 0.125


def more_values(k, v):
    k.flag = v % 2 != 0
    k.letter = letter_of(v)[0]
    k.raw = v % 0x100
    k.mode, k.level = mode_of(v), level_of(v)
    k.region = Region.west if v % 2 else Region.east
    k.old = Old.old_a if v % 2 else Old.old_b
    k.pos = pos_of(v)


def remove(values, i):
    if values:
        del values[i % len(values)]


def put(values, key, value, wanted):
    if wanted:
        values[key] = value
    elif key in values:
        del values[key]


def change(buffer, op, i, j, v, text):
    k = buffer.root
    text = text.decode()
    wide = j * 0x1555_5555_5555_5555    # over the whole range, signs too
    signed = (wide + 2 ** 63) % 2 ** 64 - 2 ** 63
    match op:
        case 0: values(k, v)
        case 1: more_values(k, v)
        case 2: fill_item(k.item, v)
        case 3:
            k.shot = shot_of(v)
            k.mark.is_ = v % 0x100
        case 4: k.title = text
        case 5: k.tags[i % 2] = text
        case 6:
            k.quad[i % 4 - 4] = v
            k.path[j % 2] = pos_of(v)
            k.switches[j % 3] = v % 2 != 0
        case 7:
            k.maybe = k.maybe_pos = None
            if v % 2:
                k.maybe, k.maybe_pos = v, pos_of(v)
        case 8: k.maybe_name = text
        case 9: k.maybe_name = None
        case 10:
            k.maybe_hero = {}
            fill_hero(k.maybe_hero, v, text)
        case 11: k.maybe_hero = None
        case 12: fill_hero(k.pair[i % 2], v, text)
        case 13: fill_hero(k.hero, v, text)
        case 14: k.scores.append(v)
        case 15: k.scores.insert(i % (len(k.scores) + 1), v)
        case 16: remove(k.scores, i)
        case 17:
            numbers = range(v, v + j * 8)
            if i % 2:
                k.scores = numbers
            else:
                k.scores += numbers
        case 18:
            if k.scores:
                k.scores[i % len(k.scores)] = v
        case 19: k.scores.reserve(len(k.scores) + j)
        case 20: k.doubles.append(v * 0.75)
        case 21: k.letters.append(letter_of(v)[0])
        case 22: k.bits.append(v % 2 != 0)
        case 23: k.modes.append(mode_of(v))
        case 24: fill_item(k.items.add(), v)
        case 25:
            at = i % (len(k.items) + 1)
            k.items.insert(at, {})
            fill_item(k.items[at], v)
        case 26: remove(k.items, i)
        case 27:
            if k.items:
                fill_item(k.items[i % len(k.items)], v)
        case 28: k.items.resize(j)
        case 29: k.maybes.append(v if v % 2 else None)
        case 30: k.triples.append((v, j, -v))
        case 31: remove(k.maybes, i)
        case 32: k.lines.append(text)
        case 33: k.lines.resize(j)
        case 34: k.lines.insert(i % (len(k.lines) + 1), text)
        case 35: remove(k.lines, i)
        case 36:
            if k.lines:
                k.lines[i % len(k.lines)] = text
        case 37: k.grid.add()
        case 38 | 39:
            if k.grid:
                k.grid[i % len(k.grid)].append(v)
        case 40: remove(k.grid, i)
        case 41 | 42: fill_hero(k.heroes.add(), v, text)
        case 43:
            at = i % (len(k.heroes) + 1)
            k.heroes.insert(at, {})
            fill_hero(k.heroes[at], v, text)
        case 44: remove(k.heroes, i)
        case 45: k.heroes.remove_if(lambda hero: hero.id % 8 == v % 8)
        case 46:
            if k.heroes:
                k.heroes[i % len(k.heroes)].name = text
        case 47:
            if k.heroes:
                fill_item(k.heroes[i % len(k.heroes)].bag.add(), v)
        case 48:
            if k.heroes:
                remove(k.heroes[i % len(k.heroes)].bag, j)
        case 49: k.scores.remove_if(lambda x: x % 4 == v % 4)
        case 50:
            if k.heroes:
                k.hero = k.heroes[i % len(k.heroes)]
        case 51: raise AssertionError("Python cannot add to a text in its place")
        case 52: k.heroes.append(k.hero)
        case 53: k.ledger[signed] = v % 0x10000
        case 54: k.quests[j] = v
        case 55: k.quests.pop(j, None)
        case 56: put(k.weights, j, v * 0.5, v % 4)
        case 57: put(k.guids, wide % 2 ** 64, v % 3 == 0, v % 4)
        case 58: put(k.by_level, level_of(j), shot_of(v), v % 4)
        case 59: fill_hero(k.by_id.add(j), v, text)
        case 60: put(k.by_id, j, None, False)
        case 61: k.groups.add(j - 8).append(v)
        case 62: put(k.groups, j - 8, None, False)
        case 63: k.stats[text] = v
        case 64: k.stats.pop(text, None)
        case 65: put(k.totals, text, v, v % 3)
        case 66: fill_hero(k.by_name.add(text), v, text)
        case 67: put(k.by_name, text, None, False)
        case 68: k.aliases[text] = text
        case 69: k.aliases.pop(text, None)
        case 70: put(k.small, i8(wide >> 56), text, v % 4)
        case 71:
            k.by_id.reserve(len(k.by_id) + j)
            k.lines.reserve(len(k.lines) + j)
        case 72: k.shots.append(shot_of(v))
        case 73: k.shots.insert(i % (len(k.shots) + 1), shot_of(v))
        case 74: remove(k.shots, i)
        case 75: put(k.cells, cell_of(j), k.cells.get(cell_of(j), 0) + v, v % 4)
        case 76: fill_hero(k.areas.add(cell_of(j)), v, text)
        case 77: put(k.areas, cell_of(j), None, False)
        case 78: buffer.tidy()
        case _: clear(k, v % 16)


def clear(k, which):
    if which == 7:
        k.title = ""
    else:
        lists = k.scores, k.lines, k.heroes, k.by_name, k.small, k.by_id, k.stats, None, k.grid, k.areas, k.shots
        (lists[which] if which < len(lists) else k.items).clear()


def batch(random):
    """Some changes: (op, i, j, v, text)."""
    changes = []
    for _ in range(random.randrange(1, 60) if random.randrange(8) == 0 else random.randrange(1, 8)):
        op = random.randrange(COUNT)
        if op in (28, 33, 79) and random.randrange(4):
            op = 41             # what shortens lists, less often
        if op == 51:
            op = 4
        # Lengths around the 7 bytes that fit into a handle, and longer ones. Few different ones when short: keys come again.
        length = random.choice((random.randrange(4), random.randrange(5, 13), random.randrange(40), random.randrange(300)))
        text = bytes(random.choices(b"abc" if length < 4 else b"abcdefghijklmnopqrstuvwxyz", k=length))
        changes.append((op, random.randrange(1000), random.randrange(24), random.randrange(100000), text))
    return changes


def make(buffer, changes):
    for one in changes:
        change(buffer, *one)
