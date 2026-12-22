"""Check the executable schedule, output and medians for inline replacements."""
from itertools import permutations, product
from pathlib import Path
import csv
import random
from statistics import median
import sys

from check_access import COMMON, WORK, lookups
from check_callbacks import saturation
from check_controls import common, layout, repeats
from check_hot import read, replay_tails
from review_stable import MODES, PADS


def inline_work():
    work = {}
    state = 39517
    for length in range(12):
        expected = 0
        for _ in range(2048):
            state = (1664525 * state + 1013904223) & 0xffffffff
            n = length if 0 < length < 11 else 1 + (state >> 16) % (3 if length == 11 else 10)
            expected += ord('a') + (state & 15) + n - 1 + n
        work['length' + str(length)] = (2048, expected)
    return work


def replay(root, filename, variants, turns=2, ms=8):
    rows = iter(read(root, filename))
    cases = [WORK, inline_work()]
    samples = {}
    for turn in range(turns):
        keys = list(product(MODES, PADS, range(2)))
        random.Random(187 + turn).shuffle(keys)
        for mode, pad, i in keys:
            order = variants.split()
            seed = 820 + PADS.index(pad) + 100 * MODES.index(mode) + 200 * i + 400 * (turn // 2)
            random.Random(seed).shuffle(order)
            for t in reversed(order) if turn % 2 else order:
                for k, (batch, checksum) in cases[i].items():
                    r = next(rows)
                    assert (int(r['turn']), r['mode'], int(r['pad']), r['tag'], r['case']) == (turn, mode, pad, t, k)
                    assert int(r['batch']) == batch and int(r['checksum']) == checksum
                    elapsed, reps = int(r['elapsed']), int(r['reps'])
                    assert elapsed >= ms * 1_000_000 and reps > 0
                    samples.setdefault((t, mode, k), []).append(elapsed / reps / batch)
    assert next(rows, None) is None
    assert all(len(v) == turns * len(PADS) for v in samples.values())
    return {k: median(v) for k, v in samples.items()}


WORDS = 'g15 ref narrow high pair half three tail one walk'
BRANCHES = 'g15 ref first block noforce growth larger other head early firsthead growhead words'
FIELDS = 'g15 ref relax bump len plain explicit twice bounded seal span clean clear headfirst headroom'
MASS = 'ref first block firsthead other'
FINALISTS = 'ref len explicit twice plain'


def summary(directory, save=False):
    rows = read(directory, 'inline_final')
    groups = {}
    for row in rows:
        key = row['case'], row['mode'], row['turn'], row['pad']
        elapsed = int(row['elapsed']) / int(row['batch']) / int(row['reps'])
        group = groups.setdefault(key, {})
        assert row['tag'] not in group and elapsed > 0
        group[row['tag']] = elapsed
    columns = 'case mode reference before_ns after_ns paired_pct wins pairs'.split()
    result = []
    for case, mode, old in product(['short', *inline_work()], MODES, ('g15', 'ref')):
        pairs = [groups[case, mode, str(turn), str(pad)] for turn, pad in product(range(6), PADS)]
        a = [p[old] for p in pairs]
        b = [p['new'] for p in pairs]
        changes = [100 * (y / x - 1) for x, y in zip(a, b, strict=True)]
        values = [case, mode, old, *(round(median(v), 5) for v in (a, b, changes)),
                  sum(x < 0 for x in changes), len(pairs)]
        result.append(dict(zip(columns, map(str, values), strict=True)))
    if save:
        with (directory / 'inline_summary.csv').open('x', newline='') as out:
            writer = csv.DictWriter(out, columns, lineterminator='\n')
            writer.writeheader()
            writer.writerows(result)
    assert read(directory, 'inline_summary') == result


def pilots(directory):
    replay(directory, 'lengths', WORDS)
    replay(directory, 'branches', BRANCHES)
    replay(directory, 'fields', FIELDS)
    lookups(directory, 'branch_common', 'g15 ' + MASS, 2, 7, COMMON)
    lookups(directory, 'field_common', FIELDS, 2, 7, COMMON)
    layout(directory, 'branch_layout', MASS, 1, (0, 1, 4), 3)
    saturation(directory, 'branch_scan', MASS, 1, 10)
    layout(directory, 'field_layout', FINALISTS, 1, (0, 1, 4), 3)
    saturation(directory, 'field_scan', FINALISTS, 1, 10)


def operations(root, builds=('main', 'g15', 'g16'), *, common_only=False):
    """Recompute both baseline rows from the same 24 triples per case."""
    orders = list(permutations(builds))
    expected = {'ordinary': WORK, 'common': COMMON,
                'integers': ('alternate', 'reserve_only', 'reuse2048', 'reuse512', 'reuse64')}
    if common_only:
        expected = {'common': COMMON}
    cases = {(mode, suite, 'default', name) for suite, names in expected.items()
             for mode, name in product(MODES, names)}
    data = {key: {} for key in cases}
    for r in read(root, 'pairs'):
        key = tuple(r[k] for k in ('mode', 'suite', 'policy', 'case'))
        turn, pad = int(r['turn']), int(r['pad'])
        assert 0 <= turn < 6 and (turn, pad) not in data[key]
        assert r['order'] == '-'.join(orders[(turn + PADS.index(pad)) % 6])
        row = {tag: float(r[tag + '_ns']) for tag in builds}
        assert min(row.values()) > 0
        data[key][turn, pad] = row
    remaining = set(product(cases, builds[:2]))
    for r in read(root, 'summary'):
        key = tuple(r[k] for k in ('mode', 'suite', 'policy', 'case'))
        old = r['baseline']
        remaining.remove((key, old))
        samples = data[key]
        assert len(samples) == 24
        x, y = ([v[tag] for v in samples.values()] for tag in (old, builds[-1]))
        ratios = [100 * (b / a - 1) for a, b in zip(x, y, strict=True)]

        def offsets(values):
            return [median(val for val, (_, p) in zip(values, samples, strict=True) if p == pad)
                    for pad in PADS]

        def spread(values):
            by_pad = offsets(values)
            return 100 * (max(by_pad) / min(by_pad) - 1)

        candidate = builds[-1]
        fields = (f'ref_ns {candidate}_ns paired_pct wins n ref_spread_pct {candidate}_spread_pct '
                  f'pad0_pct pad1_pct pad16_pct pad32_pct {candidate}_million_per_s').split()
        wanted = (median(x), median(y), median(ratios), sum(v < 0 for v in ratios), 24,
                  spread(x), spread(y), *offsets(ratios), 1000 / median(y))
        assert [round(v, 5) for v in wanted] == [float(r[k]) for k in fields]
    assert not remaining


if __name__ == '__main__':
    if not __debug__ or len(sys.argv) != 2:
        sys.exit('usage: python check_lengths.py RESULTS_DIRECTORY')
    directory = Path(sys.argv[1])
    pilots(directory)
    common(directory)
    assert (directory / 'slots' / 'repeat_summary.csv').is_file()
    replay(directory, 'inline_final', 'g15 ref new', 6, 15)
    summary(directory)
    operations(directory)
    extra = directory / 'confirm'
    repeats(extra / 'slots', ((0, 'g14'), (256, 'g14')))
    repeats(extra / 'repeats', ((0, 'g15'), (960, 'g14')))
    operations(extra / 'hot')
    replay_tails(extra / 'tails', 2048)
    print('Three screens, matched controls, owner, growth and replacement measurements verified')
