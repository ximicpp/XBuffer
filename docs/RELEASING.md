# Release process

Releases and prereleases are cut from `main`. GitHub runs public checks on every pull request and every
push to `main` (`.github/workflows/checks.yml`: the C++20 build and the full CTest with GCC 13, Clang 18,
MSVC and Apple clang, and with Clang 18 under ASan and UBSan); they are part of the evidence for a merge and a release, and the rest comes from
running the local validation scripts in this repository ([PERF_GATE.md](PERF_GATE.md), section 3 below). Tags are created and pushed by a repository
maintainer after validation and the release PR pass (pushing tags from automated runners is disabled).

## 1. Version numbers

- `XBUFFER_VERSION` at the repository root is the only version source: `MAJOR.MINOR.PATCH`, plus
  `-(alpha|beta|preview|rc).N` for prereleases, no leading zeros. CMake and the packaging tools fail on a
  malformed value.
- `xbuffer_version.hpp` carries the same version as macros (`XBUFFER_VERSION_MAJOR`, `_MINOR`, `_PATCH`,
  `_PRERELEASE`, `_STRING` and the detail prerelease code: alpha 1, beta 2, preview 3, rc 4, stable 9,
  times 1000000 plus the number). It is checked in, not generated; CMake configure, the `meta` step of
  `tools/local_validate.sh` and `tools/prepare_release.py` (create, audit, pack-prefix) refuse a tree
  whose header disagrees with `XBUFFER_VERSION`. The last two also compare `Version` in
  `csharp/XBuffer/Native.cs` with it (three numbers).
- The tag is `v` plus the version, annotated, on the merge commit of the release PR. Legacy
  `v1.0.0` and `v2.0-*` tags belong to older prototype implementations. The pre-public internal V2
  iterations are tagged `internal-3.0.0` to `internal-4.3.0` (named `v3.0.0`–`v4.3.0` until 2026-11-26,
  renamed so they are not taken for releases newer than 2.0.0; the GitHub releases of
  `internal-4.2.0` and `internal-4.3.0` are marked pre-release); check
  `git ls-remote --tags origin` for collisions.
- Stable install packages support CMake `SameMajorVersion` matching in `find_package`; prereleases
  accept only unversioned discovery plus exact `STREQUAL` checks
  ([BUILD_AND_PLATFORMS.md](BUILD_AND_PLATFORMS.md)).

### 1.1 Compatibility policy

**Pre-public internal iterations (`internal-3.x` and `internal-4.x`) did not promise API or wire compatibility between
versions**: a minor release could change the wire format or rename public API (`internal-4.2.0` did both),
and both ends of a link upgraded together.

**2.0.0 previews** (`2.0.0-preview.1` to `2.0.0-preview.9`, published from 2026-11-25 to 2026-12-02)
came before 2.0.0, released in December 2026. They were for evaluation: the public API, the wire format
and the delta format could change between previews and in 2.0.0, so both ends of a link used the same
preview. Each preview installs with `exact-full-version-only` matching.

**From 2.0.0, the first public stable release of XBuffer V2 meant for adoption by outside projects**,
versions follow Semantic Versioning, with the wire format part of the contract:

- **Major** (`X.0.0`): the only releases that may make an incompatible change: a wire or delta format
  that a reader of the previous major version rejects or reads differently, a change to how existing
  wires are read, or a source-incompatible change to the public API (a removed or renamed public name,
  a changed signature, a changed default that changes results). CHANGELOG lists each one with what
  to do.
- **Minor** (`2.Y.0`): compatible additions only: new API and options, new optional behaviour,
  performance work. Within one major version, every release reads every wire and delta that any other
  release of that major version writes, older or newer, with the same meaning, so servers and clients
  on different minor or patch releases interoperate. The schemas (the user's types) must still match,
  as K6 requires. The evidence is the cross-version corpus ([tests/compat](../tests/compat/README.md)):
  whole wires, image deltas, shared deltas, an add-only family and fixed-size messages written by
  every release, read both ways (section 3).
  Making code that had no effect fail to compile (2.2.0: assignment to a temporary proxy of a record or
  a container) is not an incompatible change. A minor release may also stop compiling code that works
  only while its content is small and fails at run time beyond that, when CHANGELOG says what to write
  instead (2.3.0: copy and move construction of a string, a container or a record with one, which
  failed for a string of more than 10 bytes or a container that is not empty).
  Nor is a changed default an incompatible change when its only effect is that an operation that used to
  fail now succeeds (2.3.0: the default growth policy). The CHANGELOG names the default and how to ask
  for the old behaviour.
  Nor is it an incompatible change when a write whose value was lost without a sign now records an error
  and changes nothing (2.3.0: a write through a proxy to a missing key, to an alternative that is not
  held or to the value of an absent `XOptional`). The CHANGELOG says what to write instead.
  Nor is a new compiler warning, also for programs that turn warnings into errors (2.4.0: an ignored result
  of `edit()` or `build()`).
- **Patch** (`2.Y.Z`): fixes only. A fix may reject an input that a check should always have rejected
  (a malformed wire, a security fix); it does not reject a wire a correct writer produces. A fix that needs a
  new function may add it; the CHANGELOG names the function and the reason (2.3.1: `grow(n)` of the
  shared-delta tables, because `resize(n)` starts a table over).
- Not covered: ABI (the library is header-only; one executable or process uses one version), names in
  `detail` namespaces, interfaces marked experimental in [USER_GUIDE.md](USER_GUIDE.md) (such as
  `XBufferPool`), the C# version ([CSHARP.md](CSHARP.md), experimental), performance numbers, the text of
  error messages and diagnostic output, and the minimum compiler and platform versions, which a minor
  release may raise.
- Stable releases (`2.0.0` and later) accept CMake `find_package` requests for any compatible version
  of the same major version (`SameMajorVersion`); prereleases remain `exact-full-version-only`.

## 2. Before release: Ir gates

The candidate commit C runs the GCC 16 and P2996 Ir gates against the previous release tag (the `ir`
and `p2996-ir` steps of section 3). Each compiler is judged separately on head ÷ base
([PERF_GATE.md](PERF_GATE.md) section 3):

- **Fail**: any total > 1.010 or any stage > 1.05. Fix it (find the PR, revert or fix) or escalate the
  data to a maintainer.
- **Warning**: any total > 1.003 or any stage > 1.02. Put the metrics and the function diff table in the
  release PR and the release notes.

Merges use the same cloud gates: class S and L PRs pass both Ir gates before merging, class L also
attaches a cache-sim comparison ([PERF_GATE.md](PERF_GATE.md) section 5a). The Mac only reviews after
merges and releases, report only.

## 2a. Cloud x86 columns

`tools/perf_gate/x86_columns.sh <slg_bench> <directory> 10` (GCC 16 `-O3`, M scale, native off, one
process per format per batch, 10 interleaved batches, one pinned core; `D3=1` adds the shared-delta
rows). `tools/perf_gate/x86_columns.py` pairs ratios by (batch, cycle ≥ 1) and judges the geometric
mean of xbuffer_trusted ÷ rival (the upper bound is printed, not judged; the host is noisy):

- Pass ≤ 1.00; warning 1.00–1.05 (run 10 more batches, judge on 20, still a warning goes in the
  release PR); fail > 1.05 (as for the Ir gates).
- UL.send, ULF.recv and bytes are report only.

## 2b. The scorecard in one command

`tools/perf_gate/repro_scorecard.sh <ref> <directory> [batches=8] [cycles=21]` reproduces the SLG
scorecard from a tag or commit on any x86-64 Linux with docker, git, python3 and network access.

- Pinned inputs: the gcc:16 image by digest, zpp_bits v4.7.6, cista v0.16, zstd v1.5.7, lz4 v1.10.0,
  fetched by commit; the `<ref>` tree via `git archive`; `slg_bench.cpp` as one translation unit, `-O3`.
- Run: M scale, seed 20261021, `SLG_REUSE=1 SLG_CASES=demo`; per batch one native-off process per
  format, one XBuffer `SLG_D3=1` process and one per rival shared encoding; interleaved, pinned to
  `CPU=` (default 2), fresh container per process. A second binary with compression runs one batch for
  zstd-3 bytes (`ZSTD=0` skips it). Compression is not timed.
- Output: `SCORECARD.md`, `scorecard.json`, `env.json` (commit, image, compiler, flags, binary hashes,
  CPU, load), `raw/`, `rawz/`, `logs/`.
- Scoring (`tools/perf_gate/scorecard.py`, today's rules): each main cell is xbuffer_trusted ÷ the
  strongest rival (D cells also against the rival's shared encoding), paired by (batch, cycle ≥ 1).
  **Win < 0.95, tie 0.95–1.05, loss > 1.05.** UL.send is report only, so 19 cells count.
- About 5 minutes to build and 25 minutes for 8 batches on a 4-core container; build nothing else
  meanwhile. `BASELINE=tools/perf_gate/scorecard_v3.6.0.json` prints a baseline per cell. Single cells
  move about 10% between runs of the same code: read the class, not the third decimal.

## 2c. Re-judging borderline D3 cells

Run one formal scorecard on C (section 2b, `CPU=2`, 8 × 21, nothing else running). A D3 main cell (DP,
DC, DPTW, DCTW) with a geometric mean between **1.02 and 1.08** is layout-sensitive and is re-judged:

1. Run the whole scorecard once under each fixed layout, on the same machine:

   ```sh
   for a in 16 32 64; do
     EXTRA_CXXFLAGS=-falign-functions=$a tools/perf_gate/repro_scorecard.sh <C> <directory>/align$a
   done
   ```

2. The cell takes the **median** of the three: ≤ 1.05 tie, > 1.05 loss. All three go into the release
   record. Other cells keep the default-layout verdict.
3. A loss: do not tag; escalate the numbers to a maintainer.

## 3. Before release: local validation

```sh
tools/local_validate.sh --release --base <previous tag>
```

`--release` adds GCC 16 TSan, the map state demo end to end (`demo`: servers A and B and the current
and the schema version-1 clients over TCP, every tier in both buffer modes and the failure inputs;
[demo/mapstate](../demo/mapstate/README.md)), the whole C++20/C++23 matrix and all client columns to
the PR tier.
Every step must pass; the Ir gates are judged per section 2. Client columns reported "not run" (no
toolchain) are stated in the release PR. The 32-bit and big-endian columns (`msvc-x86-c++20`,
`ndk-armv7-c++20`, `mingw-i686-c++20`, `armhf-c++20`, `s390x-c++20`;
[32-bit hosts](BUILD_AND_PLATFORMS.md#32-bit-hosts), [contrib/portable](../contrib/portable/README.md))
have no other check, so a missing toolchain fails them instead: `apt-get install
g++-mingw-w64-i686-posix g++-arm-linux-gnueabihf g++-s390x-linux-gnu qemu-user-static`,
`wine32:i386` (after `dpkg --add-architecture i386`) with a wine prefix made after it, MSVC with its
x86 target (`tools/msvc-wine/fetch_msvc.py /opt/msvc`) and NDK r29 (`/opt/android-ndk-r29`). Paste `REPORT.md` into the release PR.

Each step runs once on C. The steps can be divided over several machines with `--steps`, at the same
time. The GitHub checks of C, or of a pull request head with the same tree, count as its `gcc13-c++20`,
`clang18-c++20` and `msvc-c++20` columns (of the last, only the wire corpus is then checked by hand), and a
release needs one complete pass of the Apple clang check on C. After a fix, only the steps it affects run
again.

The `compat` step (in every tier, `tools/compat_corpus.sh`) checks section 1.1 across releases: C
reads the corpus every earlier release of the major version wrote ([tests/compat](../tests/compat/README.md)),
each release reads the corpus C writes, and each release still writes its frozen corpus byte for
byte. It fetches the tags first. A corpus entry that one side cannot read, or reads differently, is a
must-fix defect of C, not a note in CHANGELOG asking users to upgrade both ends together.

### 3.1 Fuzzing changed receive code (K4)

Receive code is fuzzed when it changes; a release does not repeat it for code that is the same as in
the previous release. Look at what changed between the previous tag and C in the library headers and
`contrib/portable`. For each receive entry point whose code changed (the table in
[V2_THREAT_MODEL.md](V2_THREAT_MODEL.md) section 5 lists them with their targets), its target has run for
ten minutes under ASan+UBSan with no findings, on C, or on the pull request that made the change when
C has the same code:

```sh
tools/fuzz_hosted.sh inplace_receive --seconds 600 \
  --corpus build/fuzz/corpus-inplace_receive --out build/fuzz/inplace_receive   # target names without fuzz_
```

`.github/workflows/nightly-fuzz.yml`, started by hand, runs the same for every target on GitHub's
runners. The release PR names the targets, the commits and the results, or says that no receive code
changed. On a finding, the fix puts the minimized input in `tests/fuzz/regressions/<target>/`, and the
target runs again on the fix.

Up to 2.1.1 every release ran a round over all targets (`tools/fuzz_prerelease.sh`). The script stays
for a change that reaches every receive entry point, such as a new wire format.

## 4. Release PR (class 0)

Title `Release X.Y.Z`, base `main`, version and docs only:

1. Set `XBUFFER_VERSION` and, in the same commit, the macros of `xbuffer_version.hpp` (all six;
   `python3 tools/prepare_release.py check-closure --source-dir .` names any that disagree).
2. `CHANGELOG.md`: move `## Unreleased` under `## X.Y.Z: <theme>` with two or three sentences of scope,
   and leave an empty `## Unreleased` above it. Keep entries short.
3. Update the old version in current documents: `git grep -n '<old version>' -- 'README*.md' 'docs/*.md'`.
   Measured numbers stay until a new scorecard replaces them; `docs/validation/` is not changed.
   Regenerate the single-header build and point the README's "Try it online" link at the new tag:

   ```sh
   python3 tools/amalgamate.py                        # writes single_include/xbuffer_single.hpp
   python3 tools/amalgamate.py --godbolt-link vX.Y.Z  # paste into README.md as [try-online]
   ```

   The link reads the single header from the tag, so it works once the tag is pushed (section 5).
4. Regenerate `SOURCE_MANIFEST.json` and check the packaging end to end (prepare the pinned submodules
   first, [PACKAGING.md](PACKAGING.md#fixed-inputs)):

   ```sh
   python3 tools/prepare_release.py create --source-dir . --out build/release-source
   cp build/release-source/xbuffer-X.Y.Z.manifest.json SOURCE_MANIFEST.json
   python3 tools/prepare_release.py audit \
     --archive build/release-source/xbuffer-X.Y.Z.tar.gz \
     --manifest build/release-source/xbuffer-X.Y.Z.manifest.json \
     --checksums build/release-source/SHA256SUMS
   ```

5. Freeze the corpus of the new version, so that every later release is checked against it
   ([tests/compat](../tests/compat/README.md)); a patch release that writes the same bytes as the
   previous one still gets its own file:

   ```sh
   tools/compat_corpus.sh --freeze vX.Y.Z   # writes tests/compat/corpus/vX.Y.Z.xcorpus
   ```

6. Check what the new version changes; the results on C hold for the rest, and the pull request's
   GitHub checks run the full CTest. Run `tools/local_validate.sh --steps meta,compat`, then one storage
   install:

   ```sh
   cmake -S . -B build/release-storage -DXBUFFER_STORAGE_ONLY=ON -DXBUFFER_BUILD_TESTS=OFF \
     -DCMAKE_INSTALL_PREFIX=$PWD/build/release-storage-prefix
   cmake --build build/release-storage && cmake --install build/release-storage
   python3 tools/prepare_release.py pack-prefix --prefix build/release-storage-prefix \
     --component storage --out build/release-storage-pack
   ```

Merge when sections 2 and 3 passed on C and nothing else merged into `main` after C; otherwise re-run
section 3 on the new head.

## 5. Tagging (3 commands)

`<commit>` is the release PR's merge commit; check the push with `git ls-remote` afterwards:

```sh
git fetch origin main
git tag -a vX.Y.Z <commit> -m "XBuffer vX.Y.Z"
git push origin vX.Y.Z
```

Optionally draft a GitHub release from the tag with the CHANGELOG section as the body (tick
"pre-release" for prereleases), and attach the C# package. It is made before the tag, so that every file of
the release is there when the release is approved: start `.github/workflows/native.yml` by hand on `main`
when the merge commit is its head (the package names the commit it was built from). Its artifact `package`
holds `XBuffer.X.Y.Z.nupkg`, built, tested and installed on every platform that a runner has. The workflow
does not cover NativeAOT and time: before the tag, run the C# tests once as a NativeAOT program and the
benchmark once on Apple M4 ([csharp/README.md](../csharp/README.md#tests)); results of an earlier commit
with the same code count.

## 6. When a verdict does not pass

Tag the last commit that passed sections 2 and 3 (branch the release PR from it), or postpone the
release. Changes that did not pass stay under `## Unreleased`.

## 7. After the release

- The tag is the baseline for the next version's "no regression" verdicts.
- Class-0 PR: move `bench/perf/ANCHOR` to the tag's commit and stale ledger entries to
  `bench/perf/ledger_archive.json` ([PERF_GATE.md](PERF_GATE.md) section 4).
- Mac stage review (head = tag, anchor = previous tag), report only, in the first free Mac slot; a
  regression gets a fix in the next patch release.
- Record the tag, commit, `REPORT.md` and the Mac review path in the release records.
