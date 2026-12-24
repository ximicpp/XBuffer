# Release process

Releases are cut from `main`. The maintainer creates and pushes the tags.

## 1. Version numbers

`XBUFFER_VERSION` at the repository root is `MAJOR.MINOR.PATCH`, plus `-(alpha|beta|preview|rc).N` for a prerelease.
`xbuffer_version.hpp` has the same version as macros and `csharp/XBuffer/Native.cs` as `Version`; the `meta` step of
`tools/local_validate.sh` checks that they agree. The tag is `v` plus the version. Tags `internal-*` and `v2.0-*` are
older than the first public release.

### 1.1 Compatibility policy

Since 2.0.0 versions follow Semantic Versioning, and the wire format is part of the contract:

- **Major**: the only releases with an incompatible change to a wire or delta format, to how existing wires are read,
  or to the source of programs that use the public API.
- **Minor**: additions and performance. Every 2.x release reads every wire and delta of every other 2.x release, older or
  newer, with the same meaning, so servers and clients may be on different releases with the same schema. The corpus in
  [tests/compat](../tests/compat/README.md) checks it. A minor release may refuse at compile time what never worked, make
  an operation succeed that used to fail, report an error where a value was lost without one, and add a compiler
  warning. The [CHANGELOG](../CHANGELOG.md) says what to write instead.
- **Patch**: fixes. A fix may reject a malformed wire that a check should always have rejected.
- **Not covered**: ABI, `detail` namespaces, what the [user guide](USER_GUIDE.md) marks experimental, the C# version,
  performance, message texts, and the minimum compiler and platform versions, which a minor release may raise.

`find_package` accepts any later version of the same major version; a prerelease only itself.

## 2. Before a release: performance

C is the release candidate. The `ir` and `p2996-ir` steps of section 3 compare C with the previous tag. Above 1.010 for a
total or 1.05 for a stage: fix it, or ask a maintainer. Above 1.003 or 1.02: name it in the release notes
([PERF_GATE.md](PERF_GATE.md)).

### 2a. Cloud x86 columns

`tools/perf_gate/x86_columns.sh <slg_bench> <directory> 10` times XBuffer against each rival, 10 batches on one core. At
most 1.00 passes, above 1.05 fails; in between run 10 more batches.

### 2b. The scorecard in one command

`tools/perf_gate/repro_scorecard.sh <ref> <directory> [batches=8] [cycles=21]` repeats the game server scorecard of
[PERFORMANCE.md](PERFORMANCE.md) section 3 on any x86-64 Linux with docker. It fetches pinned versions of the compiler
image and the rivals, takes about 30 minutes on 4 cores, and writes `SCORECARD.md`. Run nothing else meanwhile. A cell
moves by about 10% between runs: read win, tie or loss, not the digits.

### 2c. Borderline shared-delta cells

A shared-map cell (DP, DC, DPTW, DCTW) between 1.02 and 1.08 depends on code layout. Run the scorecard with
`EXTRA_CXXFLAGS=-falign-functions=` 16, 32 and 64; the median of the three counts. Above 1.05 do not tag.

## 3. Before a release: correctness

```sh
tools/local_validate.sh --release --base <previous tag>
```

runs every step once: the full CTest with GCC 16 and P2996 Clang, the sanitizers, every C++20 and C++23 column, the
Windows, Android, 32-bit and big-endian columns, the demos and the compatibility corpus. The script's header lists the
steps and the toolchains they need; `--steps` divides them over machines. The GitHub checks of C count for their
compilers. A column without its toolchain is named in the release pull request, but a 32-bit or big-endian one fails,
because nothing else checks those. After a fix run only what it affects.

### 3.1 Fuzzing changed receive code (K4)

Compare the library headers and `contrib/portable` with the previous tag. For each receive entry point whose code changed
([V2_THREAT_MODEL.md](V2_THREAT_MODEL.md) section 5 has the targets), run its target for ten minutes:

```sh
tools/fuzz_hosted.sh inplace_receive --seconds 600 \
  --corpus build/fuzz/corpus-inplace_receive --out build/fuzz/inplace_receive   # target names without fuzz_
```

`.github/workflows/nightly-fuzz.yml`, started by hand, does it for every target. A finding is fixed first, and its input
goes into `tests/fuzz/regressions/<target>/`.

## 4. The release pull request

Version and documents only, titled `Release X.Y.Z`:

1. Set `XBUFFER_VERSION`, the macros in `xbuffer_version.hpp`, and `Version` in `csharp/XBuffer/Native.cs`.
2. In [CHANGELOG.md](../CHANGELOG.md) move `## Unreleased` under `## X.Y.Z`: what to do when upgrading first, then what
   changed, in a few lines.
3. Replace the old version in the documents: `git grep -n '<old version>' -- '*.md'`.
4. Regenerate the single header and the README's link to it:

   ```sh
   python3 tools/amalgamate.py                        # writes single_include/xbuffer_single.hpp
   python3 tools/amalgamate.py --godbolt-link vX.Y.Z  # paste into README.md as [try-online]
   ```

5. Freeze the corpus of this version: `tools/compat_corpus.sh --freeze vX.Y.Z`.
6. Run `tools/local_validate.sh --steps meta,compat`, and install the library into an empty prefix once.

## 5. Tagging

`<commit>` is the merge commit of the release pull request:

```sh
git fetch origin main
git tag -a vX.Y.Z <commit> -m "XBuffer vX.Y.Z"
git push origin vX.Y.Z
```

Make the GitHub release from the tag, with the CHANGELOG section as its text. The C# package comes from
`.github/workflows/native.yml`, started by hand on `main` before the tag: attach `XBuffer.X.Y.Z.nupkg` from its artifact
`package`. Before that, run the C# tests once as NativeAOT ([csharp/README.md](../csharp/README.md)).

## 6. After the release

- Move `bench/perf/ANCHOR` to the tag's commit and empty `bench/perf/ledger.json`.
- Update the package recipes (`packaging/`).

## 7. When a check fails

Tag the last commit that passed, with the release pull request branched from it, or postpone the release.

## 8. Phones

A run on a real phone is worth it when storage, page handling or the client columns changed. Both scripts install a test
app, run the CTest programs in it, and compare the messages with those of a Linux build:

```sh
tools/device/android_device.sh                 # a phone in developer mode with adb; its header lists the steps
tools/device/ios_device.sh device OUT --steps build,info,ctest,slg,mem   # a Mac with Xcode and a signing team
```

Unlock the phone, plug it in and let it cool down between timed runs. Times from a phone are compared only with times from
the same phone.
