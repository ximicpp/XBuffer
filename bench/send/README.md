# Borrowed send: instruction counts (Ir gate rows)

`borrow_ir.cpp` measures `borrow_wire()` (docs/USER_GUIDE.md section 4.6) on a game unit of about 1 KB,
next to the same decision written by hand against the low-level interface, and on a unit of 23 KB.
`tools/perf_gate` builds it and reports the `borrow.*` rows of the Ir gate (docs/PERF_GATE.md):
`borrow.small.wire` may cost at most 6 instructions per call more than `borrow.small.hand` and may call
no library function.
