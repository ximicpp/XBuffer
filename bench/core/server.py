#!/usr/bin/env python3
"""The strategy game server of bench/slg with the new library, against 2.x and against other libraries.

    server.py BASE DEPS verify     every format ends in the same state of the game
    server.py BASE DEPS score      the 15 cells of tools/perf_gate/scorecard.py, all of which the new library has to win
    server.py BASE DEPS memory     what the whole run takes as one process, with glibc and with jemalloc

BASE is a checkout of 2.x as for compare.py. DEPS has zpp_bits and cista, at the commits that repro_scorecard.sh in
tools/perf_gate names and leaves in <outdir>/deps. Protocol Buffers takes part in `memory` if protoc and its library are
installed.
"""
import argparse
import concurrent.futures
import json
import os
import pathlib
import shutil
import sys

import compare
import cost

SLG = compare.ROOT / "bench" / "slg"
sys.path.insert(0, str(compare.ROOT / "tools" / "perf_gate"))
import scorecard  # noqa: E402

LIMITS = compare.LIMITS["server"]
NEW, BASE = "xbuffer_new", "xbuffer_trusted"
RIVALS = ("zpp_bits", "cista_unchecked")
CASES = {"SLG_REUSE": "1", "SLG_CASES": "demo", "SLG_NATIVE_OFF": "1"}


def build(options):
    """slg_bench for the new library and its rivals, and that of BASE for 2.x. One command each, as in repro_scorecard.sh."""
    commands = []
    for name, tree in (("new", compare.ROOT), ("2x", options.base)):
        slg = tree / "bench" / "slg"
        sources, libraries = [slg / "bench" / "slg_bench.cpp"], ["-pthread"]
        if name == "2x":
            library = ["-DSLG_WITH_XBUFFER=1", f"-I{tree}"]
        else:
            library = ["-DSLG_WITH_XBUFFER_NEW=1", f"-I{options.new / 'include'}", "-DSLG_WITH_ZPP_BITS=1", "-isystem",
                       options.deps / "zpp_bits", "-DSLG_WITH_CISTA=1", "-isystem", options.deps / "cista" / "include"]
            if options.protobuf:
                cost.execute(["protoc", f"--cpp_out={options.out}", "-I", slg / "schema", slg / "schema" / "slg.proto"])
                library += ["-DSLG_WITH_PROTOBUF=1", f"-I{options.out}"]
                sources.append(options.out / "slg.pb.cc")
                libraries.append("-lprotobuf")
        includes = [f"-I{slg / part}" for part in ("include", "adapters", "bench")]
        commands.append([options.cxx[0], "-std=c++20", "-O3", "-DNDEBUG", *compare.ALIGNED, *library, *includes, *sources,
                         "-o", options.out / f"slg-{name}", *libraries])
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        list(pool.map(cost.execute, commands))


def start(options, form, mode, *arguments, core=None, heap=None):
    program = options.out / ("slg-2x" if form == BASE else "slg-new")
    environment = {**os.environ, **CASES, **({"LD_PRELOAD": str(heap)} if heap else {})}
    pin = [] if core is None else ["taskset", "-c", core]
    return cost.execute([*pin, program, "--mode", mode, "--formats", form, *arguments], env=environment)


def measured(options, form, mode, file, **place):
    """The rows of a run at scale M."""
    start(options, form, mode, "--scale", "M", "--cycles", options.cycles, "--out", file, **place)
    return [json.loads(line) for line in file.read_text().splitlines()]


def verify(options, report):
    """The program itself compares the formats that it has. 2.x is in another one."""
    lines = [line for form in (",".join((*RIVALS, NEW, NEW + "_packed")), BASE)
             for line in start(options, form, "verify", "--scale", "S").splitlines() if line.startswith("cycle ")]
    states = {(line.split()[1], line.split("state=")[1]) for line in lines}
    cycles = len({cycle for cycle, _ in states})
    report.head("verify", "formats", "cycles")
    report.row("the state of the game", len(lines) // cycles, cycles, value=len(states), limit=cycles)


def score(options, report):
    raw = options.out / "slg-raw"
    shutil.rmtree(raw, ignore_errors=True)
    raw.mkdir()
    # Two at a time, each on a core of its own, and every batch begins with another format.
    formats = (NEW, BASE, *RIVALS)
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        for batch in range(1, options.batches + 1):
            order = [formats[(batch + i) % len(formats)] for i in range(len(formats))]
            for pair in (order[:2], order[2:]):
                files = [raw / f"head_{form}_{batch}.jsonl" for form in pair]
                list(pool.map(lambda job: measured(options, job[0], "bench", job[1], core=job[2]), zip(pair, files, (1, 2))))
    runs = {form: scorecard.load(str(raw), "head", form) for form in formats}
    report.head("score", "best rival", "ratio", "limit", "to 2.x")
    for _, cell, _, keys, kind in scorecard.CELLS:
        ratios = {form: scorecard.ratio(runs[NEW], keys, runs[form], keys)["gm"] for form in formats[1:]}
        rival = max(RIVALS, key=ratios.get)
        judged = kind == "main"
        report.row(cell, rival.split("_")[0], f"{ratios[rival]:.2f}", f"{scorecard.WIN:.2f}" if judged else "-",
                   f"{ratios[BASE]:.2f}", value=ratios[rival], limit=scorecard.WIN if judged else None)


def memory(options, report):
    formats = (NEW, BASE, *RIVALS, *(["protobuf"] if options.protobuf else []))
    heaps = [None] + ([cost.JEMALLOC] if cost.JEMALLOC else [])

    def bytes_of(job):
        heap, form = job
        file = options.out / f"slg-memory-{'jemalloc' if heap else 'glibc'}-{form}.jsonl"
        return {row["metric"]: row["bytes"] for row in measured(options, form, "proc", file, heap=heap)}

    jobs = [(heap, form) for heap in heaps for form in formats]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        results = dict(zip(jobs, pool.map(bytes_of, jobs)))
    for heap in heaps:
        least = min(results[heap, form]["PROC.rss"] for form in formats if form not in (NEW, BASE))
        report.head("jemalloc" if heap else "glibc", "MiB", "to rival", "limit", "tables")
        for form in formats:
            all_of_it, tables = (results[heap, form][f"PROC.{key}"] for key in ("rss", "pte"))
            worst = max(all_of_it / least / LIMITS["memory"], tables / all_of_it / LIMITS["page_tables"])
            report.row(form, f"{all_of_it / 2**20:.0f}", f"{all_of_it / least:.2f}",
                       f"{LIMITS['memory']:.2f}" if form == NEW else "-", f"{tables / all_of_it:.2%}",
                       value=worst, limit=1 if form == NEW else None)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("base", type=pathlib.Path)
    parser.add_argument("deps", type=pathlib.Path)
    parts = {"verify": verify, "score": score, "memory": memory}
    parser.add_argument("what", nargs="+", choices=parts)
    compare.add_options(parser)
    parser.add_argument("--batches", type=int, default=3, help="processes per format")
    parser.add_argument("--cycles", type=int, default=5, help="of the game, the first of which is not counted")
    options = compare.resolved(parser.parse_args())
    options.deps = options.deps.resolve()
    options.protobuf = "memory" in options.what and shutil.which("protoc") is not None
    build(options)
    report = cost.Report()
    for what in options.what:
        parts[what](options, report)
    if report.over:
        sys.exit(f"{report.over} over their limit")


if __name__ == "__main__":
    main()
