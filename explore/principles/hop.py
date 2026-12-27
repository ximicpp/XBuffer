#!/usr/bin/env python3
"""hop.cpp for several designs: ns of every cell, and with callgrind its instructions and the cache lines it needs.

    hop.py time|count BASE NEW [--cells 'warm.*'] [--runs 9] [--cxx g++]

BASE is a checkout of 2.x (afee66e2), NEW one of the rewrite (f999ccd). The designs are these two, NEW with the maps of
explore/native, and NEW with the patches of this directory. The second number of `count` are the misses of a first cache that
holds one operation and forgets it before the same character comes again: the lines that the operation touches.
"""
import argparse
import concurrent.futures
import fnmatch
import os
import pathlib
import random
import re
import shutil
import statistics
import subprocess
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
CORE = HERE.parent.parent / "bench" / "core"
NATIVE = HERE.parent / "native"
FLAGS = ["-std=c++20", "-O3", "-DNDEBUG", "-falign-functions=64", "-falign-loops=64", f"-I{CORE}", f"-I{NATIVE}"]
COUNT = "glibc.cpu.x86_rep_movsb_threshold=100000000:glibc.cpu.x86_rep_stosb_threshold=100000000"

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("what", choices=("time", "count"))
parser.add_argument("base", type=pathlib.Path)
parser.add_argument("new", type=pathlib.Path)
parser.add_argument("--cells", default="*")
parser.add_argument("--runs", type=int, default=9)
parser.add_argument("--cxx", default="g++")
options = parser.parse_args()

PATCHES = ("aligned", "coloured", "slide")
subjects = {"2.x": (options.base, "subject_2x.hpp"), "rewrite": (options.new / "include", "subject_new.hpp"),
            "indexed": (options.new / "include", "subject_indexed.hpp"),
            "stable": (options.new / "include", "subject_stable.hpp")}

with tempfile.TemporaryDirectory() as out, concurrent.futures.ThreadPoolExecutor(3) as pool:
    for name in PATCHES:
        tree = pathlib.Path(out) / f"with-{name}"
        shutil.copytree(options.new / "include", tree / "include")
        for patch in ("aligned", "coloured") if name == "coloured" else (name,):
            subprocess.run(["git", "apply", "--include=include/*", HERE / "patches" / f"{patch}.patch"], cwd=tree, check=True,
                           env={**os.environ, "GIT_CEILING_DIRECTORIES": out})
        subjects[name] = (tree / "include", "subject_new.hpp")
    files = {name: pathlib.Path(out) / name for name in subjects}
    list(pool.map(lambda s: subprocess.run(
        [options.cxx, *FLAGS, f"-I{subjects[s][0]}", f'-DBENCH_SUBJECT="{subjects[s][1]}"', HERE / "hop.cpp", "-o", files[s]],
        check=True), subjects))
    listed = subprocess.run([files["2.x"], "--list"], check=True, capture_output=True, text=True).stdout.split()
    cells = [c for c in listed if fnmatch.fnmatch(c, options.cells)]
    print(f"{'':22}" + "".join(f"{s:>{18 if options.what == 'count' else 10}}" for s in subjects))
    if options.what == "time":
        for cell in cells:
            times = {s: [] for s in subjects}
            for _ in range(options.runs):
                place = {**os.environ, "PLACE": str(random.randrange(2**16))}
                for s in random.sample(sorted(subjects), len(subjects)):
                    line = subprocess.run(["taskset", "-c", "1", files[s], cell], env=place, check=True, capture_output=True,
                                          text=True).stdout.split()
                    times[s].append(float(line[1]))
            print(f"{cell:22}" + "".join(f"{statistics.median(times[s]):10.0f}" for s in subjects), flush=True)
    else:
        def count(job):
            cell, s = job
            log = subprocess.run(["valgrind", "--tool=callgrind", "--collect-atstart=no", "--cache-sim=yes", "--D1=262144,8,64",
                                  "--callgrind-out-file=/dev/null", files[s], cell, "--count"], check=True, capture_output=True,
                                 text=True, env={**os.environ, "GLIBC_TUNABLES": COUNT})
            operations = int(log.stdout.split()[1])
            value = lambda name: int(re.search(name + r"\s*:?\s+([\d,]+)", log.stderr).group(1).replace(",", ""))
            return value("I +refs") / operations, value("D1 +misses") / operations
        jobs = [(cell, s) for cell in cells for s in subjects]
        found = dict(zip(jobs, pool.map(count, jobs)))
        for cell in cells:
            print(f"{cell:22}" + "".join(f"{found[cell, s][0]:10.0f}{found[cell, s][1]:8.0f}" for s in subjects))
