#!/usr/bin/env python3
"""Code size of one more small message type: fails when it grows by more than 10%.

  type_size.py --compiler gcc16|p2996 [--cxx CXX] --work DIR

Compiles type_size.cpp (C++20 field lists, -O2) with one and with three message types, both
at once; half the difference of the two object files' machine code is what a program pays for
each further type. Code that does not depend on the type belongs in functions compiled once.
After an intended change put the size it prints into RECORDED.

Exit status: 0 within the limit, 1 above it, 2 on usage or tool errors.
"""
import argparse
import shlex
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
RECORDED = {"gcc16": 24234, "p2996": 19636}  # bytes of machine code per type
LIMIT = 1.10
FLAGS = {"gcc16": [], "p2996": ["-stdlib=libc++"]}


def code_bytes(obj):
    """The object's executable sections, each function's included."""
    out = subprocess.run(["size", "-A", str(obj)], check=True, capture_output=True, text=True).stdout
    return sum(int(f[1]) for f in map(str.split, out.splitlines()) if len(f) == 3 and f[0].startswith(".text"))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", required=True, choices=sorted(RECORDED))
    ap.add_argument("--cxx", help="the compiler's command (default: g++ or clang++)")
    ap.add_argument("--work", required=True, type=Path, help="directory for the object file")
    a = ap.parse_args()
    cxx = shlex.split(a.cxx or {"gcc16": "g++", "p2996": "clang++"}[a.compiler])
    a.work.mkdir(parents=True, exist_ok=True)
    objs = {n: a.work.resolve() / f"type_size-{a.compiler}-{n}.o" for n in (1, 3)}
    try:
        jobs = [subprocess.Popen(cxx + ["-std=c++20", "-O2", "-DNDEBUG", *FLAGS[a.compiler], f"-I{HERE.parents[1]}",
                                        f"-DXB_MESSAGES={n}", "-c", str(HERE / "type_size.cpp"), "-o", str(obj)],
                                 cwd=a.work) for n, obj in objs.items()]
        if any([job.wait() for job in jobs]):
            print(f"type_size {a.compiler}: does not compile", file=sys.stderr)
            return 2
        size = (code_bytes(objs[3]) - code_bytes(objs[1])) // 2
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"type_size {a.compiler}: {e}", file=sys.stderr)
        return 2
    recorded = RECORDED[a.compiler]
    grown = size > recorded * LIMIT
    print(f"type_size {a.compiler}: {size} bytes of code per message type, recorded {recorded} "
          f"({size / recorded - 1:+.1%}): " + (f"FAIL, above {LIMIT - 1:+.0%}" if grown else "pass"))
    return 1 if grown else 0


if __name__ == "__main__":
    sys.exit(main())
