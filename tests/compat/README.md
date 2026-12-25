# Cross-version corpus

The evidence for the compatibility policy of [RELEASING.md](../../docs/RELEASING.md) section 1.1:
within one major version, every release reads every wire and delta that any other release of that
major version writes, older or newer, with the same meaning.

`compat_corpus.cpp` is one source for every release from 2.0.0 on. Built against a release's headers it
writes that release's corpus; built against any release it reads the corpus of any other. A corpus
holds, for fixed inputs:

| Entries | What |
| --- | --- |
| `w.*` | Whole wires of one root in every send form: automatic (a fresh buffer and one after many edits), dense, `free_runs` (a sparse wire), `zero_runs` (2.0.0 only; later receivers still accept it), `save_compact` with the default slack and with slack 0 |
| `d.*` | Image delta streams, a key delta and four deltas each: by compare, `touched_only`, a touches baseline, with the digest, with whole blocks (written by the 2.x releases); and a late joiner's key delta (`key_delta_into`) |
| `f.*` | An add-only family (`XSpare`, `XBUFFER_SCHEMA_FAMILY`): whole wires of both versions, a delta stream from the newer version, and the handshake hello and ack of both versions |
| `m.*` | Fixed messages: one record, a batch, and a batch of each version of an add-only family |
| `h.*` | Hash maps (`XHashMap`, experimental): a compact wire and a delta stream; written and read by releases that have it (2.3.0 on), skipped by earlier ones. The type is experimental: when its format changes, the entries of the old format may be dropped |

Each entry carries the digest of its content (every field, read through the public API) and, for wires
and image deltas, the hash of the image it loads as. A reader takes each entry every way the stable
API offers (full-check load, `XReceiver` reload admit and full, the bounds-tier view of a dense wire,
`apply_delta`, the other version of the family, the views of a fixed message), requires the writer's
digest and image, and edits each whole wire and saves it again. An entry that a reader cannot read, or
reads differently, is a defect to fix before the next release.

## The frozen corpora

`corpus/vX.Y.Z.xcorpus` is what release X.Y.Z wrote. The files are never changed: they are what the
releases out there send. Every revision of `compat_corpus.cpp` must still read them, so:

- never change what an existing case writes or how its digest is formed; add new cases under new
  names;
- use only interfaces that 2.0.0 has, and guard anything newer or since moved with
  `XBUFFER_VERSION_AT_LEAST` or `__has_include`, so that every release still builds the file.

3.0 broke the first rule once: it no longer has `XVariant` and shared deltas, which the root of `w.*`
and `d.*` and the entries `s.*` used. The eight corpora of 2.x were written again without them, each by
its own release; the files before that are in the tag `v2.5.0`.

## Running it

- CTest `test_compat_corpus` (every build that runs the little-endian tests): the working tree writes
  its corpus twice (the same bytes) and reads it, then reads every frozen corpus, which CMake embeds.
- `tools/compat_corpus.sh` (the `compat` step of `tools/local_validate.sh`; under a minute on 4 cores): builds this file against the working tree and against the tag of
  every frozen corpus (`git fetch origin --tags` first), checks that each release still writes its
  frozen corpus byte for byte, and lets every build read every corpus: the working tree reads what each
  release wrote and each release reads what the working tree writes. Writes `REPORT.md` in
  `build/compat-corpus`.
- `tools/compat_corpus.sh --freeze vX.Y.Z` writes `corpus/vX.Y.Z.xcorpus`: from the tag when it exists,
  otherwise from the working tree when `XBUFFER_VERSION` is X.Y.Z. The release PR freezes its own
  version this way ([RELEASING.md](../../docs/RELEASING.md) section 4); until the tag exists the
  working tree stands for that release.

The corpora are little-endian wires; the big-endian extension reads wires through
`contrib/portable` and has its own test (`test_portable`).
