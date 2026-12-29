#!/usr/bin/env python3
"""A server that passes whole messages on over TCP, bench/forward: this version against 2.x and rewrite/core.

    forward.py BASE CORE verify    every message that comes out of the server says what it has to say
    forward.py BASE CORE time      the processor time of the server per message, all of it with the sockets, and what the
                                   library has of it; the bytes on the wire
    forward.py BASE CORE memory    what the server takes per object that it holds

BASE is a checkout of 2.x as for compare.py, CORE one of rewrite/core. Three processes on three cores, so nothing else may run.
Linux only.
"""
import argparse
import concurrent.futures
import itertools
import json
import pathlib
import statistics

import compare
import cost

SOURCE = compare.ROOT / "bench" / "forward"
VERSIONS = ("new", "core", "2x")
# Messages, those that are read in place, where each takes two system calls, and the objects of a full server.
KINDS = {"unit": (400000, 50000, 100000), "player": (40000, 25000, 20000), "region": (5000, 5000, 1000)}
# What the server does with each message: the work, the way in and out, and whether it holds a server full of objects, which lie
# in no cache, or as many as it has links.
CELLS = {
    "pass on": ("pass", "stream", False),
    "read one field": ("route", "stream", False),
    "change": ("change", "stream", False),
    "change, in place": ("change", "place", False),
    "change, full server": ("change", "stream", True),
    "same, in place": ("change", "place", True),
}


def build(options):
    trees = {"new": options.new / "include", "core": options.core / "include", "2x": options.base}
    commands = [[options.cxx[0], "-std=c++20", "-O3", "-DNDEBUG", *compare.ALIGNED, f'-DFORWARD_SUBJECT="subject_{version}.hpp"',
                 "-isystem", tree, f"-I{compare.ROOT / 'bench' / 'slg' / 'include'}", SOURCE / "forward.cpp",
                 "-o", options.out / f"forward-{version}"] for version, tree in trees.items()]
    with concurrent.futures.ThreadPoolExecutor(len(commands)) as pool:
        list(pool.map(cost.execute, commands))


def run(options, version, kind, cell, *more):
    work, way, full = CELLS[cell]
    collected, in_place, objects = KINDS[kind]
    count = in_place if way == "place" else collected
    return cost.execute([options.out / f"forward-{version}", "--kind", kind, "--work", work, "--io", way, "--count", count,
                         "--objects", objects if full else 1, "--cores", options.cores, *more])


def verify(options, report):
    for version, kind, cell in itertools.product(VERSIONS, KINDS, list(CELLS)[:4]):
        run(options, version, kind, cell, "--count", 1000, "--verify")
    report.head("verify", "messages")
    report.row("all as they have to be", len(VERSIONS) * len(KINDS) * 4 * 1000)


def time(options, report):
    for kind in KINDS:
        report.head(kind, "cpu", "library", "receive", "change", "image", "bytes", "library/cpu")
        for cell in CELLS:
            runs = {version: [] for version in VERSIONS}
            for batch in range(options.batches):
                for i in range(len(VERSIONS)):
                    version = VERSIONS[(batch + i) % len(VERSIONS)]
                    result = json.loads(run(options, version, kind, cell))
                    clocked = json.loads(run(options, version, kind, cell, "--clock"))
                    parts = {part: clocked[f"{part}_ns"] for part in ("receive", "change", "image")}
                    runs[version].append({"cpu": result["cpu_ns"], "library": sum(parts.values()), **parts, "bytes": result["out_bytes"],
                                          "share": sum(parts.values()) / clocked["cpu_ns"]})
            for other in VERSIONS[1:]:
                def ratio(key):
                    pairs = [(new[key], old[key]) for new, old in zip(runs["new"], runs[other], strict=True)]
                    return f"{statistics.median(new / old for new, old in pairs):.2f}" if all(old for _, old in pairs) else "-"

                report.row(f"{cell}, to {other}", *map(ratio, ("cpu", "library", "receive", "change", "image", "bytes")),
                           f"{statistics.median(result['share'] for result in runs['new']):.0%}")


def memory(options, report):
    report.head("memory per object", *(f"{version}, B" for version in VERSIONS), "to 2.x", "to core")
    for kind, cell in itertools.product(KINDS, list(CELLS)[4:]):
        results = {version: json.loads(run(options, version, kind, cell)) for version in VERSIONS}
        new, core, old = (results[version]["objects_kb"] * 1024 / results[version]["objects"] for version in VERSIONS)
        report.row(f"{kind}, {CELLS[cell][1]}", f"{new:.0f}", f"{core:.0f}", f"{old:.0f}", f"{new / old:.2f}", f"{new / core:.2f}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("base", type=pathlib.Path)
    parser.add_argument("core", type=pathlib.Path)
    parts = {"verify": verify, "time": time, "memory": memory}
    parser.add_argument("what", nargs="+", choices=parts)
    compare.add_options(parser)
    parser.add_argument("--batches", type=int, default=7, help="processes per cell and version")
    parser.add_argument("--cores", default="1,2,3", help="of the server in front, the one that is measured, and the one behind")
    options = compare.resolved(parser.parse_args())
    options.core = options.core.resolve()
    build(options)
    report = cost.Report()
    for what in options.what:
        parts[what](options, report)


if __name__ == "__main__":
    main()
