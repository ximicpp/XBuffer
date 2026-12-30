# Contributing

Open a pull request into `v3/handle`, the branch of this version ([README](README.md#which-version-is-this)). For a security
problem follow [SECURITY.md](SECURITY.md) instead of opening an issue.

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure      # one test: -R test_maps
python3 tools/check_repo.py                                # rules for text, links and versions
```

This needs a C++20 compiler and nothing else. On this branch GitHub runs it when the workflow *Checks* is started by hand, on the
platforms that [docs/BUILD.md](docs/BUILD.md#what-is-checked) names. Run after a change what the change can affect, once:

| A change of | Also |
| --- | --- |
| Growing, keys, layout or alignment | `tools/native_targets.sh linux-i386` and one of the Windows targets |
| What happens at run time in the core or an extension | [`bench/core`](bench/README.md#core) for the operations concerned, with GCC and Clang |
| `include/xbuffer/ext/untyped*.hpp`, `csharp/` | the C# tests ([csharp/README.md](csharp/README.md)); CTest has those of Python, which uses the same library |
| Receiving | the same tests with `-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-fsanitize=address,undefined` |

`tools/native_targets.sh TARGET` builds the tests for one target and runs them, with wine, qemu or a simulator where needed.
The first lines of each file in [cmake/toolchains](cmake/toolchains) name the tools that it takes.

## Tests

| Directory | What it holds |
| --- | --- |
| `tests/api` | headers that compile alone, and what must not compile: `refused.cpp` has each case with its error |
| `tests/public` | everything a program can do, through the interface alone. Many tests compare the library with a model of `std` containers over random changes |
| `tests/extensions` | the same for transactions, deltas, the handshake, evolution and fixed messages |
| `tests/format` | a reader of the [format](docs/FORMAT.md) that shares no code with the library, and the samples of messages |
| `tests/package` | the installed package: a program that finds it with `find_package()` |
| `csharp/tests`, `python/tests` | the same random changes in C#, in Python, in C++ and by two of them in turn on one message; the bytes have to be equal ([C#](csharp/README.md#tests), [Python](python/README.md#work-on-it)) |

`tests/debugger`, the scripts in `contrib/debugger`, the recipes in `packaging` and the program of `bench/cppcon2024` are still
those of `v3/native`, and the build leaves them out.

- What a call returns and what is in the buffer afterwards is written in [docs/API.md](docs/API.md): a change there comes with a
  test, and the other way round.
- Code that receives needs a test with damaged messages.

## Code

- Classes in PascalCase, functions in snake_case, `mPascalCase` members, constants in UPPER_SNAKE_CASE, namespace `xbuffer`.
- The core includes no extension. What it offers to them is in [docs/API.md](docs/API.md#inside-the-library).
- The core has at most 7,000 lines, and a file at most 800. What few programs need is an extension.
- **Once format version 1 is frozen its bytes do not change** ([docs/FORMAT.md](docs/FORMAT.md)), and neither do the files in
  `tests/format/samples`.
- English only, in code, comments and documents.
- A comment says what the code is and why it has this shape, not what it used to be. Keep comments that explain a shape by its
  speed, with the reason: nothing else stops a later cleanup from undoing it.
- Each fact is in one document. Numbers that were measured are in [docs/PERFORMANCE.md](docs/PERFORMANCE.md).

## Speed

[`bench/core/limits.toml`](bench/core/limits.toml) says how long each operation may take, relative to 2.x. A change stays within
the limits, with GCC and with Clang; only the maintainer changes one.

## Versions

`XBUFFER_VERSION` is `MAJOR.MINOR.PATCH`, plus `-(alpha|beta|preview|rc).N` for a prerelease.

- **Major**: the only releases that may change the format of messages, frames and hellos, or break programs that use what
  [docs/API.md](docs/API.md) describes, without its section "Inside the library".
- **Minor**: additions and speed. Programs with different minor versions talk to each other and read each other's files.
- **Patch**: fixes. One may refuse a damaged message that should always have been refused.
- **Not covered**: C# and Python, speed, the texts of messages, and the oldest compilers and platforms, which a minor release may
  raise.

A prerelease promises nothing.

## A release

Releases are cut from `main`. The maintainer decides on them and pushes the tags.

1. Run the tests once on every platform that [docs/BUILD.md](docs/BUILD.md#what-is-checked) lists for a release, let targets
   read each other's messages (`tools/native_targets.sh --write` and `--read`), and run `.github/workflows/native.yml` by hand.
   After a fix run again only what it affects.
2. Compare the speed with the limits once: `bench/core/compare.py` and `bench/core/server.py`, with GCC and Clang.
3. In a pull request of its own set the version in `XBUFFER_VERSION`, `include/xbuffer/version.hpp` and
   `csharp/XBuffer/Native.cs`, and give the first section of [CHANGELOG.md](CHANGELOG.md) its number: what to do when upgrading
   first, then what changed.
4. Tag the merged commit: `git tag -a vX.Y.Z <commit> -m "XBuffer vX.Y.Z"`, push the tag, and make the GitHub release with that
   section as its text and the C# package, the artifact `package` of `native.yml`, attached.
5. Update the recipes ([packaging](packaging/README.md)).
