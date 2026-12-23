"""Exercise G21 rejection paths on copies in a new directory. Never edit the input archive."""
import csv
import json
from pathlib import Path
import shutil
import sys

import check_g21 as replay


def reject(out, name, folder, filename, field, check):
    check(folder)
    target = out / name
    shutil.copytree(folder, target)
    path = target / filename
    with path.open(newline="") as f:
        rows = list(csv.reader(f))
    i = rows[0].index(field)
    rows[1][i] = str(int(rows[1][i]) + 1)
    with path.open("w", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(rows)
    try:
        check(target)
    except AssertionError:
        print("rejected", name)
    else:
        raise RuntimeError(f"accepted corrupted {name}")


def main(root, out):
    if out == root or root in out.parents:
        sys.exit("use a fresh directory outside the input archive")
    out.mkdir()
    final = root / "emplace"
    reject(out, "caller", final / "matched", "g21.csv", "nested", replay.nested_match.check)
    reject(out, "factory", root / "aligned", "positions.csv", "cache",
           lambda d: replay.proxy_population.check(d, True))
    reject(out, "work", root / "pilot/d9", "samples.csv", "check",
           lambda d: replay.layout.check(d, replay.PILOTS[-1].split(), 5, 3, offsets=replay.layout.FINE, seed=2119))
    reject(out, "growth", final / "tails", "tail_long.csv", "growth",
           lambda d: replay.replay_tails(d, 2048, replay.TAGS))
    reject(out, "population", final / "population", "times.csv", "turn", replay.population_pairs)
    reject(out, "adjacent", final / "population", "adjacent.csv", "used",
           lambda d: replay.proxy_pair.check(d / "adjacent.csv", json.loads((d / "manifest.json").read_text())))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 3:
        sys.exit("usage: check_g21_failures.py G21_RESULTS NEW_DIRECTORY")
    main(*(Path(p).resolve() for p in sys.argv[1:]))
