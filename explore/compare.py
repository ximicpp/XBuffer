#!/usr/bin/env python3
"""The prototypes against 2.x and the rewrite, on the cells of bench/core.

    compare.py BASE NEW [CELL ...] [--runs 9] [--cores 3] [--cxx g++] [--out DIR]

BASE is a checkout of 2.x (afee66e2), NEW one of the rewrite with its library; bench/core comes from this tree. Prints the
time in ns of 2.x, and those of the others divided by it. The time is the lower quartile of the runs, because a cloud machine
has slow seconds that hit one run and not the next.
"""
import argparse
import collections
import concurrent.futures
import fnmatch
import os
import pathlib
import queue
import random
import statistics
import subprocess

EXPLORE = pathlib.Path(__file__).resolve().parent
HERE = EXPLORE / "handles"
CORE = EXPLORE.parent / "bench" / "core"
FLAGS = ["-std=c++20", "-O3", "-DNDEBUG", "-falign-functions=64", "-falign-loops=64"]
PROTOTYPES = {"offsets": [], "slots": ["-DMIM_SLOTS"], "packed": ["-DMIM_SLOTS", "-DMIM_SPLICE"]}
KEEP_HEAP = "glibc.malloc.trim_threshold=1000000000:glibc.malloc.mmap_threshold=1000000000"

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("base", type=pathlib.Path)
parser.add_argument("new", type=pathlib.Path)
parser.add_argument("cells", nargs="*")
parser.add_argument("--runs", type=int, default=9)
parser.add_argument("--cores", type=int, default=3)
parser.add_argument("--cxx", default="g++")
parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("/tmp/explore-handles"))
options = parser.parse_args()
options.out.mkdir(parents=True, exist_ok=True)

files = collections.defaultdict(list)
jobs = []
for subject, tree, header in (("2.x", options.base, "subject_2x.hpp"), ("rewrite", options.new / "include", "subject_new.hpp")):
    for program in ("characters", "small", "operations"):
        file = options.out / f"{subject}-{program}-{options.cxx}"
        files[subject].append(file)
        jobs.append([options.cxx, *FLAGS, f"-I{tree}", f'-DBENCH_SUBJECT="{header}"', CORE / f"{program}.cpp", "-o", file])
for name, defines in PROTOTYPES.items():
    file = options.out / f"{name}-{options.cxx}"
    files[name].append(file)
    # The rewrite is only there because characters.hpp names it.
    jobs.append([options.cxx, *FLAGS, *defines, f"-I{HERE}", f"-I{CORE}", f"-I{options.new / 'include'}",
                 '-DBENCH_SUBJECT="subject_new.hpp"', HERE / "bench.cpp", "-o", file])
for name in ("stable", "indexed"):   # the rewrite with maps whose records do not move
    file = options.out / f"{name}-{options.cxx}"
    files[name].append(file)
    jobs.append([options.cxx, *FLAGS, f"-I{EXPLORE / 'native'}", f"-I{CORE}", f"-I{options.new / 'include'}",
                 f'-DBENCH_SUBJECT="subject_{name}.hpp"', CORE / "characters.cpp", "-o", file])
COLUMNS = ("rewrite", "stable", "indexed", *PROTOTYPES)
with concurrent.futures.ThreadPoolExecutor(options.cores) as pool:
    list(pool.map(lambda job: subprocess.run(job, check=True), jobs))

has = {}   # cell -> subject -> file
for subject, programs in files.items():
    for file in programs:
        for cell in subprocess.run([file, "--list"], check=True, capture_output=True, text=True).stdout.split():
            has.setdefault(cell, {})[subject] = file
        for line in subprocess.run([file, "--sizes"], check=True, capture_output=True, text=True).stdout.splitlines():
            print(f"{subject:8} {line} bytes")
wanted = [cell for cell, subjects in has.items() if {"2.x", "offsets"} <= subjects.keys()
          and (not options.cells or any(fnmatch.fnmatch(cell, p) for p in options.cells))]

cores = queue.Queue()
for core in range(1, 1 + options.cores):
    cores.put(core)


def measure(cell):
    core = cores.get()
    times = collections.defaultdict(list)
    for _ in range(options.runs):
        environment = {**os.environ, "PLACE": str(random.randrange(2**16)),
                       "GLIBC_TUNABLES": KEEP_HEAP if cell.startswith("one.") else ""}
        for subject in random.sample(sorted(has[cell]), len(has[cell])):
            out = subprocess.run(["taskset", "-c", str(core), has[cell][subject], cell], env=environment, check=True,
                                 capture_output=True, text=True).stdout.split()
            times[subject].append(float(out[1]))
    cores.put(core)
    return {subject: statistics.quantiles(t, n=4)[0] for subject, t in times.items()}


print(f"{'':24}{'2.x ns':>10}" + "".join(f"{s:>10}" for s in COLUMNS))
with concurrent.futures.ThreadPoolExecutor(options.cores) as pool:
    for cell, times in zip(wanted, pool.map(measure, wanted)):
        base = times.get("2.x")
        columns = [f"{times[s] / base:10.2f}" if s in times else " " * 10 for s in COLUMNS]
        print(f"{cell:24}{base:10.1f}" + "".join(columns), flush=True)
