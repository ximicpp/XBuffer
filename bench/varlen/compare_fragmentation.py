"""Compare fragmentation.cpp CSV traces at refusal and at their common prefix."""
import argparse
import csv
from itertools import groupby
from pathlib import Path
from statistics import mean


KEY = ("limit", "fields", "chunk", "pattern")
NAMES = ["round_robin", "skew_80", "jitter", "assign", "vector"]


def cases(path):
    with path.open(newline="", encoding="utf8") as f:
        rows = ({k: int(v) for k, v in r.items()} for r in csv.DictReader(f))
        for key, group in groupby(rows, lambda row: tuple(row[k] for k in KEY)):
            trace = list(group)
            if not trace[-1]["stop"] or any(r["stop"] for r in trace[:-1]):
                raise ValueError(f"missing or premature stop at {key}")
            yield key, trace


def compare(a, b):
    for (key, left), (other, right) in zip(cases(a), cases(b), strict=True):
        if key != other:
            raise ValueError(f"case mismatch: {key} and {other}")
        row = dict(zip(KEY, key))
        stop = min(left[-1]["step"], right[-1]["step"])
        row["common_steps"] = stop
        for tag, trace in (("base", left), ("next", right)):
            # All block changes have trace rows. A write into spare capacity
            # changes none of the common-prefix counters below.
            prefix = next(r for r in reversed(trace) if r["step"] <= stop)
            last = trace[-1]
            row[tag + "_steps"] = last["step"]
            row[tag + "_live"] = last["live"]
            for k in ("moves", "copied", "used", "holes", "biggest", "logical"):
                row[tag + "_" + k] = prefix[k]
        yield row


def summary(group, rows):
    changes = [r["next_steps"] - r["base_steps"] for r in rows]
    stats = dict(group=group, cases=len(rows), more=sum(x > 0 for x in changes),
                 same=changes.count(0), fewer=sum(x < 0 for x in changes))
    for tag in ("base", "next"):
        stats[tag + "_percent"] = round(100 * mean(r[tag + "_live"] / r["limit"] for r in rows), 3)
        for key in ("moves", "copied", "used"):
            stats[tag + "_" + key] = sum(r[tag + "_" + key] for r in rows)
    return stats


def write(path, rows):
    with path.open("w", newline="", encoding="utf8") as f:
        writer = csv.DictWriter(f, fieldnames=rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("out", type=Path, help="new output directory")
    args = parser.parse_args()
    rows = list(compare(args.base, args.candidate))
    if len(rows) != len({tuple(r[k] for k in KEY) for r in rows}):
        raise ValueError("duplicate case")
    totals = []
    for i in sorted({r["pattern"] for r in rows}):
        name = NAMES[i] if i < len(NAMES) else f"secondary_every_{i - 3}"
        totals.append(summary(name, [r for r in rows if r["pattern"] == i]))
    totals.append(summary("all", rows))
    args.out.mkdir()
    write(args.out / "cases.csv", rows)
    write(args.out / "summary.csv", totals)
    print(totals[-1])


if __name__ == "__main__":
    main()
