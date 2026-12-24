# Inputs that once made a fuzz harness fail

`<target>/` has the inputs of `../fuzz_<target>.cpp`, each as libFuzzer saved it (after `-minimize_crash`), and the test
`fuzz_<target>_replay` runs them with every compiler. A pull request that fixes a finding adds its input here; none is
ever removed. Names that begin with a dot are skipped (`.gitkeep`).

```bash
build/bin/Release/fuzz_v2_wire_replay tests/fuzz/regressions/v2_wire crash-0123abcd    # directories and files
```

`test_v2_fuzz` runs the harness of `v2_wire` with inputs that it makes itself. A failure there names the command that runs
that case alone (`test_v2_fuzz --replay <seed> <case>`), and `XBUFFER_FUZZ_DUMP_DIR=<dir>` writes its input to a file.
