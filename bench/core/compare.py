#!/usr/bin/env python3
"""Compares the new library with 2.x on the programs of this directory.

    compare.py BASE time  [CELL ...]     nanoseconds, against the limits of limits.toml
    compare.py BASE count [CELL ...]     instructions, with callgrind

BASE is a checkout of 2.x at the commit that limits.toml names. A CELL may have wildcards: 'flat.*'; without one all are
measured. ../README.md says how the numbers are taken.
"""
import argparse
import concurrent.futures
import fnmatch
import itertools
import os
import pathlib
import queue
import random
import re
import statistics
import subprocess
import sys
import tempfile
import tomllib

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
SUBJECTS = ("2x", "new")
PROGRAMS = ("characters", "small", "operations", "crowd")
# changes.cpp, transactions and deltas, joins them when the new library has these two.
LIMITS = tomllib.loads((HERE / "limits.toml").read_text())

# glibc copies long blocks with `rep movsb`, which callgrind counts as one instruction per byte.
COUNT_TUNABLES = "glibc.cpu.x86_rep_movsb_threshold=100000000:glibc.cpu.x86_rep_stosb_threshold=100000000"
# In a program that has nothing else on its heap, glibc returns the end of the heap to the system and takes it back again.
# Those page faults are not the library's: a server's heap has other things behind a buffer.
KEEP_HEAP = "glibc.malloc.trim_threshold=1000000000:glibc.malloc.mmap_threshold=1000000000"
# Without this the time of a short loop depends on the place that the linker finds for it, by up to 1.5 times.
ALIGNED = ("-falign-functions=64", "-falign-loops=64")
# Some of that is left. So a cell that is over its limit gets two more runs, with the code laid out in other ways.
LAYOUTS = (ALIGNED, ("-falign-functions=64", "-falign-loops=32"), ("-falign-functions=128", "-falign-loops=64"))


def tunables(cell):
    return KEEP_HEAP if cell.startswith("one.") else ""


def family(compiler):
    return "clang" if "clang" in pathlib.Path(compiler).name else "gcc"


def limit(cell):
    """0 for a cell that has none."""
    return next(value for pattern, value in LIMITS["time"].items() if fnmatch.fnmatchcase(cell, pattern))


class Build:
    """The programs of one compiler: 2.x and the new library, for unmarked or marked messages."""

    def __init__(self, options, compiler, marked):
        self.options, self.compiler, self.marked = options, compiler, marked
        self.name = family(compiler) + (" marked" if marked else "")

    def file(self, program, subject, layout=0):
        parts = (program, subject, pathlib.Path(self.compiler).name, *(["marked"] if self.marked else []),
                 *([f"layout{layout}"] if layout else []))
        return self.options.out / "-".join(parts)

    def job(self, program, subject, layout=0):
        flags = ["-std=c++20", "-O3", "-DNDEBUG", *LAYOUTS[layout], f'-DBENCH_SUBJECT="subject_{subject}.hpp"']
        if self.marked:
            flags += ["-DBENCH_MARKED=1"] + (["-DXBUFFER_SCRUB=1"] if subject == "2x" else [])
        tree = self.options.base if subject == "2x" else self.options.new
        flags += ["-I" + str(tree if subject == "2x" else tree / "include")]
        file = self.file(program, subject, layout)
        return [self.compiler, *flags, str(HERE / f"{program}.cpp"), "-o", str(file)], file, tree

    def program_of(self, cell):
        return next(p for p in PROGRAMS if cell in cells_of(self.file(p, "2x")))

    def cell_files(self, cell, layout=0):
        return [self.file(self.program_of(cell), subject, layout) for subject in SUBJECTS]


def newest(tree):
    """When something that a program is compiled from was last changed."""
    files = itertools.chain(HERE.glob("*.[chi]*"), (HERE.parent / "cppcon2024").glob("*.hpp"), tree.glob("*.hpp"),
                            tree.glob("include/**/*.hpp"))
    return max(f.stat().st_mtime for f in files)


def compile_one(job):
    command, file, tree = job
    if file.exists() and file.stat().st_mtime > newest(tree):
        return None
    result = subprocess.run(command, capture_output=True, text=True)
    return None if result.returncode == 0 else " ".join(command) + "\n" + result.stderr[:4000]


def compile_all(jobs):
    with concurrent.futures.ThreadPoolExecutor(max(1, os.cpu_count() // 2)) as pool:
        errors = [error for error in pool.map(compile_one, jobs) if error]
    if errors:
        sys.exit("\n".join(errors))


CELLS = {}


def cells_of(file):
    if file not in CELLS:
        CELLS[file] = subprocess.run([file, "--list"], check=True, capture_output=True, text=True).stdout.split()
    return CELLS[file]


def run(command, environment):
    result = subprocess.run(command, env={**os.environ, **environment}, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f"{' '.join(map(str, command))}: {result.stderr[-2000:]}")
    return result


def ratios(times):
    """Those of the pairs. The machine is up to 1.5 times faster or slower for seconds, which mostly meets both of a pair."""
    return [new / old for old, new in zip(*times)]


def ratio(times):
    return statistics.median(ratios(times))


def spread(times):
    """The distance of the quartiles of the ratios as a part of their median."""
    values = ratios(times)
    if len(values) < 4:
        return 0.0
    low, middle, high = statistics.quantiles(values, n=4)
    return (high - low) / middle


def time_cell(cell, files, runs, cores, generator):
    """The times of both programs, which run in pairs; each pair has its data at another place, see frame.hpp. Of a process it is
    the fastest of its measurements, which are 25 and of 2 ms each: what disturbs them only makes them longer."""
    times = [[], []]
    core = cores.get()
    try:
        for attempt in range(3):
            for _ in range(runs):
                place = str(generator.randrange(2**16))
                for i in random.sample(range(2), 2):
                    out = run(["taskset", "-c", str(core), files[i], cell],
                              {"PLACE": place, "GLIBC_TUNABLES": tunables(cell)}).stdout.split()
                    times[i].append(float(out[2]))
            if spread(times) <= 0.10:
                break
    finally:
        cores.put(core)
    return times


def show_time(cell, times, lowest):
    """Prints a row. Is the cell over its limit? `lowest` is the lowest ratio of all runs."""
    old, new = map(statistics.median, times)
    allowed = limit(cell)
    over = bool(allowed) and ratio(times) > allowed
    sure = spread(times) <= 0.10 or lowest > allowed
    verdict = "" if not over else "  OVER" if sure else "  over, but too unsteady to tell"
    print(f"{cell:24}{old:12.1f}{new:12.1f}{ratio(times):8.2f}{f'{allowed:.2f}' if allowed else '-':>7}"
          f"{spread(times):9.0%}{verdict}", flush=True)
    return over and sure


def show_times(options, build, cells):
    cores = queue.Queue()
    for core in range(1, 1 + options.cores):
        cores.put(core)
    print(f"\n{build.name:24}{'2.x ns':>12}{'new ns':>12}{'ratio':>8}{'limit':>7}{'spread':>9}")

    def measure(cells, layout):
        def one(cell):
            generator = random.Random(f"{cell} {layout}")
            return time_cell(cell, build.cell_files(cell, layout), options.runs, cores, generator)

        with concurrent.futures.ThreadPoolExecutor(options.cores) as pool:
            yield from zip(cells, pool.map(one, cells))

    # One run, or three if that is over the limit: one alone can be off by 7%. The middle one counts.
    again = {}
    for cell, times in measure(cells, 0):
        if ratio(times) <= (limit(cell) or float("inf")):
            show_time(cell, times, ratio(times))
        else:
            again[cell] = [times]
    layouts = range(1, len(LAYOUTS))
    compile_all([build.job(program, subject, layout) for program in sorted({build.program_of(cell) for cell in again})
                 for subject in SUBJECTS for layout in layouts])
    for layout in layouts:
        for cell, times in measure(list(again), layout):
            again[cell].append(times)
    return sum(show_time(cell, sorted(runs, key=ratio)[len(runs) // 2], min(map(ratio, runs)))
               for cell, runs in again.items())


def count_cell(job):
    file, cell = job
    with tempfile.TemporaryDirectory() as directory:
        result = run(["valgrind", "--tool=callgrind", "--collect-atstart=no", f"--callgrind-out-file={directory}/out",
                      file, cell, "--count"], {"GLIBC_TUNABLES": COUNT_TUNABLES})
    collected = re.search(r"Collected *: *(\d+)", result.stderr)
    return int(collected[1]) / int(result.stdout.split()[1])


def show_counts(options, build, cells):
    print(f"\n{build.name:24}{'2.x':>12}{'new':>12}{'ratio':>8}   instructions per operation")
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        counts = pool.map(count_cell, [(file, cell) for cell in cells for file in build.cell_files(cell)])
        for cell in cells:
            old, new = next(counts), next(counts)
            print(f"{cell:24}{old:12.1f}{new:12.1f}{new / old:8.2f}", flush=True)
    return 0


def add_options(parser):
    parser.add_argument("--new", type=pathlib.Path, default=ROOT, help="the tree of the new library (this one)")
    parser.add_argument("--out", type=pathlib.Path, default=ROOT / "build" / "bench-core", help="where the programs go")
    parser.add_argument("--cxx", nargs="+", default=["g++", "clang++"])


def resolved(options):
    options.base, options.new, options.out = (p.resolve() for p in (options.base, options.new, options.out))
    options.out.mkdir(parents=True, exist_ok=True)
    return options


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("base", type=pathlib.Path)
    parser.add_argument("what", choices=("time", "count"))
    parser.add_argument("cells", nargs="*", metavar="CELL")
    add_options(parser)
    parser.add_argument("--marked", action="store_true", help="messages exchanged with players, against XBUFFER_SCRUB=1")
    parser.add_argument("--runs", type=int, default=9, help="processes per cell and program")
    parser.add_argument("--cores", type=int, default=1, help="cells measured at the same time")
    options = resolved(parser.parse_args())

    builds = [Build(options, compiler, options.marked) for compiler in options.cxx]
    compile_all([build.job(program, subject) for build in builds for program in PROGRAMS for subject in SUBJECTS])

    over = 0
    for build in builds:
        cells = [c for p in PROGRAMS for c in cells_of(build.file(p, "2x"))
                 if not options.cells or any(fnmatch.fnmatchcase(c, pattern) for pattern in options.cells)]
        if not cells:
            sys.exit("no such cell; the programs list theirs with --list")
        over += (show_times if options.what == "time" else show_counts)(options, build, cells)
    if over:
        sys.exit(f"{over} over their limit")


if __name__ == "__main__":
    main()
