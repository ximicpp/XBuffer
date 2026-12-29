#!/usr/bin/env python3
"""The library prototype with offsets against 2.x and against the library of this tree, on the cells of bench/core.

    compare.py BASE time|count [CELL ...] [--runs 9] [--cores 3] [--cxx g++] [--out DIR]

BASE is a checkout of 2.x (afee66e2). Prints the ns or the instructions of 2.x, then those of the library and of the prototype
divided by them, and the prototype divided by the library. A time is the lower quartile of the runs, because a cloud machine
has slow seconds that hit one run and not the next.
"""
import argparse
import collections
import concurrent.futures
import fnmatch
import math
import os
import pathlib
import queue
import random
import re
import statistics
import subprocess

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
CORE = ROOT / "bench" / "core"
FLAGS = ["-std=c++20", "-O3", "-DNDEBUG", "-falign-functions=64", "-falign-loops=64"]
PROGRAMS = ("characters", "small", "operations", "crowd")
SUBJECTS = ("2.x", "library", "offsets")
KEEP_HEAP = "glibc.malloc.trim_threshold=1000000000:glibc.malloc.mmap_threshold=1000000000"
COUNT_TUNABLES = "glibc.cpu.x86_rep_movsb_threshold=100000000:glibc.cpu.x86_rep_stosb_threshold=100000000"

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("base", type=pathlib.Path)
parser.add_argument("mode", choices=("time", "count"))
parser.add_argument("cells", nargs="*")
parser.add_argument("--runs", type=int, default=9)
parser.add_argument("--cores", type=int, default=3)
parser.add_argument("--cxx", default="g++")
parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("/tmp/explore-offsets"))
options = parser.parse_args()
options.out.mkdir(parents=True, exist_ok=True)


def file_of(subject, program):
    return options.out / f"{subject}-{program}-{pathlib.Path(options.cxx).name}"


def job(subject, program):
    header, tree = ("subject_2x.hpp", options.base) if subject == "2.x" else ("subject_new.hpp", ROOT / "include")
    source = (HERE / "bench" if subject == "offsets" else CORE) / f"{program}.cpp"
    return [options.cxx, *FLAGS, f"-I{tree}", f"-I{CORE}", f'-DBENCH_SUBJECT="{header}"', source, "-o", file_of(subject, program)]


def newest():
    return max(f.stat().st_mtime for d in (HERE, CORE, ROOT / "include") for f in d.rglob("*.[chi]*"))


def build(command):
    if not command[-1].exists() or command[-1].stat().st_mtime < newest():
        subprocess.run(command, check=True)


with concurrent.futures.ThreadPoolExecutor(options.cores) as pool:
    list(pool.map(build, [job(s, p) for s in SUBJECTS for p in PROGRAMS]))

where = {}   # cell -> program
for program in PROGRAMS:
    lists = [subprocess.run([file_of(s, program), "--list"], check=True, capture_output=True, text=True).stdout.split()
             for s in SUBJECTS]
    where |= {cell: program for cell in lists[0] if all(cell in names for names in lists)
              and (not options.cells or any(fnmatch.fnmatch(cell, p) for p in options.cells))}
    if not options.cells:
        sizes = [dict(line.split() for line in subprocess.run([file_of(s, program), "--sizes"], check=True, capture_output=True,
                                                              text=True).stdout.splitlines()) for s in SUBJECTS]
        for name in sizes[2]:
            print(f"{name:26}" + "".join(f"{s.get(name, ''):>10}" for s in sizes) + "  bytes")

cores = queue.Queue()
for core in range(1, 1 + options.cores):
    cores.put(core)


def time_of(cell):
    core = cores.get()
    times = collections.defaultdict(list)
    for _ in range(options.runs):
        environment = {**os.environ, "PLACE": str(random.randrange(2**16)),
                       "GLIBC_TUNABLES": KEEP_HEAP if cell.startswith("one.") else ""}
        for subject in random.sample(SUBJECTS, 3):
            out = subprocess.run(["taskset", "-c", str(core), file_of(subject, where[cell]), cell], env=environment, check=True,
                                 capture_output=True, text=True).stdout.split()
            times[subject].append(float(out[1]))
    cores.put(core)
    return [statistics.quantiles(times[s], n=4)[0] if options.runs > 1 else times[s][0] for s in SUBJECTS]


def count_of(cell):
    counts = []
    for subject in SUBJECTS:
        result = subprocess.run(["valgrind", "--tool=callgrind", "--callgrind-out-file=/dev/null", "--collect-atstart=no",
                                 file_of(subject, where[cell]), cell, "--count"], check=True, capture_output=True, text=True,
                                env={**os.environ, "GLIBC_TUNABLES": COUNT_TUNABLES})
        counts.append(int(re.search(r"Collected : (\d+)", result.stderr)[1]) / int(result.stdout.split()[1]))
    return counts


print(f"{'':26}{'2.x':>10}{'library':>10}{'offsets':>10}{'off/lib':>10}")
logs = []
with concurrent.futures.ThreadPoolExecutor(options.cores) as pool:
    for cell, (old, library, new) in zip(where, pool.map(time_of if options.mode == "time" else count_of, where)):
        logs.append(math.log(new / library))
        print(f"{cell:26}{old:10.1f}{library / old:10.2f}{new / old:10.2f}{new / library:10.2f}", flush=True)
print(f"{'geometric mean':56}{math.exp(statistics.mean(logs)):10.2f}")
