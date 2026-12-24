# Add-only type evolution: instruction counts (Ir gate rows)

`family_ir.cpp` measures a send, a receive and a delta between two versions of one add-only family
(`XSpare`, `XBUFFER_SCHEMA_FAMILY`; docs/SCHEMA_EVOLUTION.md sections 1 to 4) against the same work
between two programs of one version. `tools/perf_gate` builds it and reports the `family.*` rows of the
Ir gate (docs/PERF_GATE.md): every `.in_family` row must equal its `.same` row.

The stored-data converter between generations and its bench (`evolution_ir.cpp`, `run_ir.sh`) were
removed on 2026-12-08; https://github.com/ximicpp/XBuffer/blob/v2.5.0/docs/ARCHIVED_EVIDENCE.md names the last commit that holds them.
