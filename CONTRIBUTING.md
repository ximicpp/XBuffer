# Contributing

Open a pull request into `main`. For a security problem follow [SECURITY.md](SECURITY.md) instead of opening an issue.

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure      # one test: -R test_maps
python3 tools/check_repo.py                                # rules for text, links and versions
```

This needs a C++20 compiler and nothing else. GitHub runs it for every pull request on the platforms that
[docs/BUILD.md](docs/BUILD.md#what-is-checked) names. Run after a change what the change can affect, once:

| A change of | Also |
| --- | --- |
| Growing, keys, layout or alignment | `tools/native_targets.sh linux-i386` and one of the Windows targets |
| What happens at run time in the core or an extension | [`bench/core`](bench/README.md#core) for the operations concerned, with GCC and Clang |
| `include/xbuffer/ext/untyped*.hpp`, `csharp/` | the C# tests ([csharp/README.md](csharp/README.md)) |
| Receiving | the same tests with `-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-fsanitize=address,undefined` |

`tools/native_targets.sh TARGET` builds the tests for one target and runs them, with wine, qemu or a simulator where needed.
The first lines of each file in [cmake/toolchains](cmake/toolchains) name the tools that it takes.

## Tests

| Directory | What it holds |
| --- | --- |
| `tests/api` | headers that compile alone, and what must not compile: `refused.cpp` has each case with its error |
| `tests/public` | everything a program can do, through the interface alone. Many tests compare the library with a model of `std` containers over random changes |
| `tests/format` | a reader of the [format](docs/FORMAT.md) that shares no code with the library, and the frozen messages |
| `tests/package`, `tests/debugger` | the installed package, and the scripts for debuggers |

- What a call returns and what is in the buffer afterwards is written in [docs/API.md](docs/API.md): a change there comes with a
  test, and the other way round.
- Code that receives needs a test with damaged messages.
- With `-DXBUFFER_TEST_2X=ON` the same tests also run on 2.x, taken from the history of the repository. Where the two are meant
  to differ is in [INTENDED_DIFFERENCES.md](tests/public/INTENDED_DIFFERENCES.md).

## Code

- Classes in PascalCase, functions in snake_case, `mPascalCase` members, constants in UPPER_SNAKE_CASE, namespace `xbuffer`.
- The core includes no extension. An extension uses only the [hooks](docs/API.md#hooks) of the core.
- The core has at most 7,000 lines, and a file at most 800. What few programs need is an extension.
- **The bytes of format version 1 do not change** ([docs/FORMAT.md](docs/FORMAT.md)), and neither do the files in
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
  [docs/API.md](docs/API.md) describes, without its section "Hooks".
- **Minor**: additions and speed. Programs with different minor versions talk to each other and read each other's files.
- **Patch**: fixes. One may refuse a damaged message that should always have been refused.
- **Not covered**: C#, speed, the texts of messages, and the oldest compilers and platforms, which a minor release may raise.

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
