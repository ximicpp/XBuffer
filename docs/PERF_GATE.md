# Performance gate

Instruction counts (Ir, from valgrind's callgrind) on a cloud machine catch regressions before a merge and before a
release. They never prove that something is faster: published speed numbers are in [PERFORMANCE.md](PERFORMANCE.md).

## 1. What a change needs before it is merged

| Change | Checks |
| --- | --- |
| The library | The GitHub checks (`checks.yml`: full C++20 CTest with GCC 13, Clang 18, MSVC and Apple clang, and Clang 18 under ASan and UBSan), and `tools/local_validate.sh --steps "meta asan ir p2996-ir asm compat"` |
| Anything else | The GitHub checks, which skip a change of Markdown only, and `--steps meta` |

Each check runs once, on the merge result, and after a fix only what the fix affects runs again. In a chain of pull
requests the top one runs everything; the others run `--steps "ir p2996-ir asm" --base <parent>` and merge from
the bottom up.

## 2. How it counts

The steps `ir` (GCC 16) and `p2996-ir` (P2996 Clang) run `tools/perf_gate/perf_gate.py`. It builds the library of three
commits with the benchmarks of the head: **anchor** (the last release, `bench/perf/ANCHOR`), **base** (the merge base)
and **head**. It checks that every benchmark gives the right result, then counts the instructions of each stage. Counts
do not depend on the machine's load, so there are no stored baselines. glibc's `rep movsb` paths are switched off, because
callgrind counts them per byte.

| Metrics | Program | What |
| --- | --- | --- |
| `slg.*`, `slgd.*` | `bench/slg` | The game server scenarios; `slgd.whole` is a whole run |
| `formal.*` | `bench/formal` | Load, query, mutate, emit, reload |
| `reloc.*` | `bench/reloc` | Container operations, one by one |
| `family.*` | `bench/evolution/family_ir.cpp` | Messages between two versions of one add-only family |
| `borrow.*` | `bench/send/borrow_ir.cpp` | `borrow_wire()` |
| `inplace.*` | `bench/receive/inplace_ir.cpp` | `prepare()` and `commit()` against `reload()` |
| `scope.*` | `bench/scope/scope_ir.cpp` | A buffer that outgrew its slot in an `edit()` |
| `proxy.*` | `bench/proxy/proxy_ir.cpp` | Single writes through proxies |

A commit whose API does not fit the head's benchmarks is built with its own; the report says "different bench".

## 3. Thresholds

| Subject | Warning | Failure |
| --- | --- | --- |
| Totals (`slg.A` to `slg.D`, `slgd.whole`, `formal.read_sum`, `mutate`, `emit_after`, `load`, `reload`), head ÷ base | > 1.003 | > 1.010 |
| A stage with at least 5% of its scenario, and every row of `reloc`, `family`, `borrow`, `inplace`, `scope` and `proxy`, head ÷ base | > 1.020 | > 1.050 |
| Totals, head ÷ anchor, less what the ledger exempts | > 1.010 | > 1.020 |

Within the head, and with no exemption: every `family.*.in_family` row equals its `.same` row; `borrow.small.wire` costs
at most 6 instructions more than `borrow.small.hand` and calls nothing; every `inplace.*.prepare` row costs less than its
`.reload` row; every `scope.*.grown` row equals its `.fresh` row.

## 4. Ledger

An intended regression gets an entry in `bench/perf/ledger.json`, in the pull request that causes it:

```json
{
  "id": "pr26-mutate", "pr": 26, "metric": "formal.mutate", "compiler": "*", "max_ratio": 1.03,
  "reason": "output -23% for 2.4% more instructions in the mutate stage",
  "evidence": "where the measurement is",
  "approved_by": "maintainer (review link, date)"
}
```

`metric` may end in `*`; `compiler` is `*`, `gcc16` or `p2996`. Entries above 2% need the maintainer's approval. First try
to move a new cold path (errors, rare cases) into a `[[gnu::noinline]]` function: many regressions are only inlining.
After a release `ANCHOR` moves to its tag and the ledger starts empty.

## 5. Reading the result

`ir-<compiler>/summary.md` in the work directory has the verdict and, for every metric with a warning or failure, the
functions that changed most; `gate.json` has every row. A function marked "suspected inlining change" moved into or out of
its caller. The mark explains a result and exempts nothing.

- **Cache**: instruction counts do not see memory access. For a change of allocation, page or prefetch code run
  `perf_gate.py` with `--cache-sim` and put its table into the pull request; it only warns.
- **Machine code** (`asm`): `tools/perf_gate/asm_equal.py` says whether the benchmark programs of base and head have the
  same instructions. When they do, there is nothing to measure. The step also runs `type_size.py`, which fails when the
  code for one more message type grows by over 10%.

## 6. Running it by hand

It needs GCC 16 or the P2996 Clang, valgrind and Python 3:

```sh
git submodule update --init external/typelayout
git clone https://github.com/USCiLab/cereal.git /tmp/cereal && git -C /tmp/cereal checkout ebef1e92
W=build/perf-gate
python3 tools/perf_gate/perf_gate.py prepare --work $W --base origin/main --head HEAD
python3 tools/perf_gate/perf_gate.py run --work $W --compiler gcc16 --cereal /tmp/cereal/include
```

A new benchmark program is one file with `--list`, `--check` and `--row <row> N`, like `bench/send/borrow_ir.cpp`, and an
entry in `perf_gate.py`.
