# Archived evidence

Historical records were removed from the working tree to keep it small. Nothing was rewritten: each
batch below last existed, unchanged, at the named commit or tag. To restore files into the working tree
without switching branches, run `git checkout <commit> -- <paths>`; to only read one, run
`git show <commit>:<path>`.

| Removed | Last present at | Paths |
| --- | --- | --- |
| 2026-12-08: experimental add-ons in their own headers: JSON dump, stored-data evolution (lineage, `evolve`), schema freeze tool, with their tests, fuzz target, bench and the map demo's lock tool | `1af2bfae889503bf1778324dd456353106ced8de` (main) | `xbuffer_dump.hpp`, `xbuffer_evolution.hpp`, `xbuffer_schema_freeze.hpp`, `tests/test_dump.cpp`, `tests/test_schema_evolution.cpp`, `tests/test_schema_lineage.cpp`, `tests/test_schema_freeze.cpp`, `tests/schema_evolution/`, `tests/schema_freeze/` (its snapshot headers moved to `tests/schema_snapshot/`), `tests/xvariant/lineage_fail.cpp`, `tests/fuzz/fuzz_schema_evolution.cpp`, `tests/fuzz/regressions/schema_evolution/`, `bench/evolution/evolution_ir.cpp` and `run_ir.sh`, `demo/mapstate/src/schema_freeze.cpp`, `demo/mapstate/schema.lock` |
| 2026-12-08: device mesh demo (off by default, built by no validation step) | `1af2bfae889503bf1778324dd456353106ced8de` (main) | `demo/mesh/` and its CMake option `XBUFFER_BUILD_MESH_DEMO` |
| 2026-12-08: tools no script, CMake file or release step uses: VM-allocator stage scripts and benches, stage 3 candidate generators, dated handoff scripts and their tests | `1af2bfae889503bf1778324dd456353106ced8de` (main) | `tools/audit_vm_allocator.py`, `tools/bench_proxy.cpp`, `tools/bench_relocating_storage.cpp`, `tools/bench_vm_*.cpp`, `tools/benchmark_vm_stage1.py`, `tools/collect_vm_allocator_diagnostics.py`, `tools/describe_tests.py`, `tools/restore_handoff_20261019.py`, `tools/run_perf_compare.sh`, `tools/run_vm_*.py`, `tools/stage3-preregister.json`, `tools/stage3_candidates_*.py`, `tools/test_benchmark_vm_stage1.py`, `tools/test_vm_allocator_*.cpp`, `tools/test_vm_automatic_tail_candidate.cpp`, `tools/verify_vm_handoff.py`, `tools/verify_mac_handoff_20261020.py`, `tools/verify_c14_evidence_bundle_20261020.py`, `tools/tests/test_audit_vm_allocator.py`, `tools/tests/test_stage3_*.py`, `tools/tests/test_vm_allocator*.py`, `tools/tests/test_vm_automatic_trace.py`, `tools/tests/test_vm_pool_matrix.py`, `tools/tests/test_verify_vm_handoff.py` |
| 2026-11-17: superseded docs and run records | `68bf7ddb8b69e4924ac4bf2a07571bce13c4fb6e` (main) | `docs/STABLE_VM_STORAGE_DESIGN.md`, `docs/STABLE_VM_STORAGE_MIGRATION.md`, `docs/STABLE_VM_STORAGE_VALIDATION.md`, `docs/perf/`, `docs/validation/vm-observability/`, `tools/schema_guard/VALIDATION_*_20261028.md`, `bench/cppcon2024/results/2026-11-16/`, `bench/cppcon2024/results/2026-11-16-pr292/`, `bench/cppcon2024/results/2026-11-17-fair/`; per-release performance tables of internal-3.0.0–internal-3.6.0 and the long CHANGELOG are in the history of `docs/PERFORMANCE.md` and `CHANGELOG.md` |
| 2026-11-17: Chinese-language documents (the repository is English only) | `7165187461c29202337cb29573702752a97e7565` (main) | `README.zh-CN.md`, `docs/validation/vm-final/`, `docs/handoff-history/`, `docs/perf/round2-20261021/`, `docs/perf/round3-20261021/`, `docs/perf/vm-owner-scaling/`, `docs/perf/gcc16-20261026/` |
| 2026-11-17: LLM/agent files and openspec | `9f4ec86f` (main) | `CLAUDE.md`, `AGENTS.md`, `.claude/`, `openspec/changes/` |
| 2026-10-27: V1/VM-era documents, experiments and root handoff files | `3d62fff1b69b32277d4170bd67ca909d68087ee8` (`next_cpp26`) | `docs/VM_*.md` (except `VM_PACKAGING.md` and `VM_VALIDATION_RUNNER.md`, renamed to `PACKAGING.md` and `VALIDATION_RUNNER.md`), `docs/V1_*`, `docs/BOOST_*`, `experiments/`, `HANDOFF.md`, `HANDOFF_GITHUB_20261019.md`, `HANDOFF_MAC_20261020.md`, `PROMPT_MAC_20261020.md` |
| W9a switch: handoff and C14 iteration evidence (about 254 MB) | Tag `archive/codex-mac-continuation-20261020` (also `archive/claude-mac-candidates-20261020`) | `handoff/`, `docs/coordination/`, `tools/c14_handoff_20261020/`, `tools/c14_iteration_20261019/`, `tools/c14_iteration_20261020_v2/`, `accepted-executed/`, `accepted-generated/` |

For the tag, fetch it first (`git fetch origin --tags`). The scripts that read the handoff paths of
the last row (`verify_mac_handoff_20261020.py`, `verify_c14_evidence_bundle_20261020.py`,
`restore_handoff_20261019.py`, `verify_vm_handoff.py`) were removed on 2026-12-08 (second row).

Kept in the tree because tests read them: `docs/validation/2026-10-15-vm-followup/` and
`docs/validation/2026-10-15-vm-stage2/`. Files under `docs/validation/` are frozen records and may still
name removed paths.
