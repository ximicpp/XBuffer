"""Rebuild or time G21 comparisons in new directories from an x64 MSVC developer shell."""
import argparse
from pathlib import Path
import subprocess
import sys

from check_g21 import REGULAR, DENSE
from nested_trace import G21
import nested_factor
from review_stable import HERE


def run(tool, *args):
    print(tool, *args, flush=True)
    subprocess.run([sys.executable, "-B", HERE / (tool + ".py"), *args], check=True)


def prepare(build, roots):
    build.mkdir()
    run("review_g14", build / "images", "--g21", "--prepare", *roots)
    run("review_stable", build / "fixed", "--prepare", *roots[1:])
    run("typed_density", build / "typed", "--prepare-g21", build / "images", *roots[1:])
    run("pressure", "--g21", build / "press", *roots)
    run("nested_trace", "--g21", build / "trace", *roots)
    run("nested_init", "--g21", build / "init", *roots[1:])
    for name, flags in (("layout", []), ("fine", ["--fine"]), ("group", ["--fine", "--group"])):
        (build / name).mkdir()
        for tag, root in zip(G21, roots, strict=True):
            if name != "layout" and tag == G21[0]:
                continue
            run("nested_layout", build / name / tag, "--prepare", root, *flags)
    nested_factor.prepare(build / "factor", roots[-1])
    run("nested_match", build / "matched", "--prepare", build / "fine", roots[-1])
    run("nested_shape", "--g21", build / "shape", build / "layout", build / "images", build / "typed",
        build / "fixed")


def measure(build, out):
    def grid(index, dense=False):
        name, turns, ms, seed = (DENSE if dense else REGULAR)[index]
        run("nested_layout", build / ("fine" if dense else "layout"), "--measure", out / name,
            "--tags", *G21[1:], "--turns", str(turns), "--ms", str(ms), "--seed", str(seed),
            *(["--fine"] if dense else []))

    out.mkdir()
    grid(0)
    grid(0, True)
    run("nested_factor", out / "factor", "--measure", build / "factor")
    run("review_g14", build / "images", "--g21", "--measure", out / "ordinary", "--ms", "18")
    run("proxy_repeat", build / "images", out / "proxy.csv")
    grid(1, True)
    grid(1)
    run("nested_match", build / "matched", "--measure", out / "matched")
    run("nested_layout", build / "group", "--measure", out / "group", "--tags", *G21[1:],
        "--turns", "6", "--ms", "4", "--seed", "5201", "--fine", "--group")
    run("typed_density", build / "typed", "--measure", out / "population")
    grid(2)
    grid(2, True)
    run("measure_tails", build / "fixed", out / "tails", "--g21", "--batches", "2048")
    run("typed_density", build / "typed", "--measure", out / "reverse", "--reverse")
    run("nested_layout", build / "fine", "--measure", out / "repeat", "--tags", *G21[1:],
        "--turns", "8", "--ms", "6", "--seed", "5031", "--fine")
    run("nested_layout", build / "layout", "--measure", out / "regular", "--tags", *G21[1:],
        "--turns", "8", "--ms", "6", "--seed", "5011")
    run("review_g14", build / "images", "--g21", "--measure", out / "repeat" / "ordinary", "--ms", "18")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    steps = parser.add_mutually_exclusive_group(required=True)
    steps.add_argument("--prepare", nargs=3, type=Path, metavar=("G19", "G20", "G21"))
    steps.add_argument("--measure", type=Path)
    args = parser.parse_args()
    if not __debug__:
        parser.error("enable assertions")
    if args.prepare:
        prepare(args.build.resolve(), [r.resolve() for r in args.prepare])
    else:
        measure(args.build.resolve(), args.measure.resolve())
