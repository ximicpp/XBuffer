#!/usr/bin/env python3
"""Fills the Unity project with the C# tests, the benchmark and the native libraries.

    python3 csharp/tests/unity/prepare.py PLATFORM=DIRECTORY ...

PLATFORM is where Unity looks for the libraries of one platform, such as
x86_64, macOS, iOS or Android/arm64-v8a; DIRECTORY has its xbuffer_core and
xbuffer_peer. Needs the .NET SDK, which compiles MemoryPack's side of the
benchmark. Then open the project in Unity 2022.3 or later and press Play, or
use its menu XBuffer. Run this again after a change of the tests.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

UNITY = pathlib.Path(__file__).resolve().parent
TESTS = UNITY.parent
REPOSITORY = TESTS.parents[1]
# MemoryPack and what it needs, except System.Memory and others that Unity has.
MANAGED = ("MemoryPackWorld", "MemoryPack.Core", "System.Collections.Immutable", "System.Runtime.CompilerServices.Unsafe")


def fresh(path):
    shutil.rmtree(path, ignore_errors=True)
    path.mkdir(parents=True)
    return path


def main(arguments):
    libraries = [argument.partition("=") for argument in arguments]
    if not libraries or not all(platform and directory for platform, _, directory in libraries):
        sys.exit(__doc__)

    sources = fresh(UNITY / "Assets" / "Tests")
    for file in [*TESTS.glob("*.cs"), *(TESTS / "Messages").glob("*.cs"), TESTS / "bench" / "Bench.cs"]:
        shutil.copy(file, sources)
    # Unity reads any file named .bytes as it is.
    corpora = fresh(UNITY / "Assets" / "Resources" / "corpus")
    for file in (REPOSITORY / "tests" / "compat" / "corpus").glob("*.xcorpus"):
        shutil.copy(file, corpora / (file.name + ".bytes"))

    plugins = fresh(UNITY / "Assets" / "Plugins")
    for platform, _, directory in libraries:
        files = [file for file in pathlib.Path(directory).iterdir()
                 if "xbuffer_core" in file.name or "xbuffer_peer" in file.name]
        if len(files) < 2:
            sys.exit(f"{directory} does not have both libraries")
        (plugins / platform).mkdir(parents=True)
        for file in files:
            shutil.copy(file, plugins / platform)

    with tempfile.TemporaryDirectory() as out:
        subprocess.run(["dotnet", "publish", TESTS / "bench" / "MemoryPackWorld", "-c", "Release", "-f", "netstandard2.1",
                        "--artifacts-path", out + "/artifacts", "-o", out + "/lib", "-v", "quiet"], check=True)
        for name in MANAGED:
            shutil.copy(pathlib.Path(out, "lib", name + ".dll"), plugins)
    print(f"{UNITY} is ready for " + ", ".join(platform for platform, _, _ in libraries))


main(sys.argv[1:])
