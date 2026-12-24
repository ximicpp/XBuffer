# Threat model

What XBuffer protects against when it receives an untrusted wire, what it does not, and what the program must
add. How to deploy it is in [DEPLOYMENT.md](DEPLOYMENT.md), the exact checks in
[WIRE_FORMAT.md](WIRE_FORMAT.md).

## 1. Attackers

| Attacker | Can |
| --- | --- |
| A1 a malicious client | Send any bytes; knows the schema and its fingerprint |
| A2 a compromised peer server | The same, with very large messages |
| A3 a man in the middle, without TLS | Read and rewrite wires |
| A4 a client receiving data | Read every byte sent to it |

Out of scope: attackers in the same process, side channels, defects in the compiler or standard library.

## 2. Entry points

Untrusted bytes enter only through these, in every build (with and without reflection and exceptions):

- `XBuffer<T>::load` / `try_load` and every call of `XReceiver<XLink::from_client>`: the full check, or the
  bounds check for `view`;
- the same calls, and `apply_sync`, with `XCheck::full` or `XCheck::bounds` on any other link;
- the handshake, `accept_schema_hello` and `read_schema_ack` (at most 64 KiB);
- the fixed-size messages, `view_fixed_message`, `view_fixed_batch` and `peek_fixed_batch_tag`.

The bounds check guarantees that no const access leaves the wire, that a walk is linear in its size and that a
`bool` is 0 or 1. Values may still be garbage: blocks can overlap, keys can be out of order. The trusted check
(`XCheck::admit`) is **not** an entry point for untrusted input. It does not compile on `from_client`, unless
the program is built with `XBUFFER_CHECK_UPLINK=0`. Neither is `apply_delta`, which has only that check; it and
`apply_sync` never compile on `from_client`.

## 3. Threats

| ID | Threat | Status |
| --- | --- | --- |
| T1 | A crafted wire makes the receiver read or write out of bounds | Protected. Every library change runs the full CTest under ASan and UBSan, and receive code that changed is fuzzed before a release (section 5) |
| T2 | A changed field value | **Not protected**: a wire has no checksum and no signature. Use TLS or sign the messages |
| T3 | A forged schema fingerprint | Gains nothing: the wire is checked against the receiver's own type |
| T4 | Resource exhaustion | Bounded by `maximum_capacity` (section 3.1) |
| T5 | Old bytes of deleted data in a wire | Protected with `XBUFFER_SCRUB=1`; a type marked `XBUFFER_CLIENT_VISIBLE` cannot be sent without it, except with `save_compact` (section 3.2) |
| T6 | Compilers that read one wire differently | Checked: every compiler loads every other's wire corpus before a release |
| T7 | Invalid business values | **Not protected**: check them in the program |

### 3.1 Resource exhaustion (T4)

- **R1** A sparse wire of 184 bytes can declare a size close to 2 GiB. Without a limit the receiver would
  reserve that much and spend 140 ms on it. Checking the length of the wire is not enough: the buffer's
  `maximum_capacity` rejects it before anything is reserved. The default, 64 MiB, is too much for client data;
  set a smaller one. On trusted links the `admit` check raises the limit to what the sender declares.
- **R2** Many small free blocks cost memory and time linear in the declared size, so the same limit bounds
  them.
- **R3** The number of buffers, queues, decompressed length and time per request are the program's to limit.

### 3.2 Old content in a wire (T5)

A wire is a copy of the arena's bytes. Where old bytes could come from:

| Path | Default build | With `XBUFFER_SCRUB=1` |
| --- | --- | --- |
| P1 freed blocks | Zeroed when freed, always: deltas rely on it. Holes of a *received* wire keep the sender's bytes, so rebuild client data with `save_compact` before forwarding it | Same |
| P2 spare capacity: removed elements, tails of shortened strings | Sent until overwritten | Zeroed |
| P3 implicit padding of records and map entries | Carries bytes of the value it was built from, often from the stack; `save_compact` copies it too | Zeroed in elements that the library builds or moves |
| P4 content from before a `reset()` | Stays in the spare parts of the new content's blocks, so one send buffer can carry a part of the previous receiver's message | Zeroed |

`save_compact` leaves out P1, P2 and P4 in every build, except inside padding. Give wire types no implicit
padding: `XBUFFER_REQUIRE_NO_PADDING(T)` finds it, and `XBUFFER_CLIENT_VISIBLE(T)` refuses it on a send.

## 4. Mitigations

| ID | Mitigation |
| --- | --- |
| M1, M2 | A load without a limit uses the default limit; the error names the declared size and the limit |
| M3 | Freed blocks are zeroed (P1) |
| M4 | `XBUFFER_SCRUB_ERASED`, `XBUFFER_SCRUB_POPPED`: zero what containers vacate (P2) |
| M6 | `XBUFFER_SCRUB_PADDING`: zero padding (P3); `XBUFFER_REQUIRE_NO_PADDING(T)` and `XBUFFER_REJECT_IMPLICIT_PADDING` refuse it at compile time |
| M7 | `XBUFFER_CLIENT_VISIBLE(T)`: a send that could carry P2, P3 or P4 does not compile |

### 4.1 Hardening switches

All are off by default. Set them the same way in every unit of a program. `XBUFFER_SCRUB=1` turns on the four
`SCRUB` switches, `XBUFFER_HARDENED=1` all six; CMake has an option for each of the two.

| Switch | When on | Cost (instructions, game workloads) |
| --- | --- | --- |
| `XBUFFER_SCRUB_POPPED` | `pop_back()` zeroes the element | Up to 2% of an update |
| `XBUFFER_SCRUB_ERASED` | `clear`, `resize`, `erase` and shorter values zero what they vacate; `clear()` is then O(n) | Up to 4% of an apply |
| `XBUFFER_SCRUB_PADDING` | Padding of elements the library builds or moves is zeroed | Up to 2% |
| `XBUFFER_SCRUB_RESET` | `reset()` zeroes the used bytes | 2 to 4% of a send |
| `XBUFFER_PIN_QUARANTINE` | Blocks freed in a scope are reused only after it, so an invalidated reference still reads the old content; saves, deltas and clones inside a scope are refused with `borrowed` | Under 0.5%; 13% on a loop of small edits |
| `XBUFFER_SAVE_SELF_CHECK` | Saves check the arena header and that the output does not overlap the buffer | 2 to 6% of a small send |

`XBUFFER_CHECK_UPLINK` is on by default and saves about 46 instructions per client message when it is off.
**Without it any client can make the server read or write out of bounds with one crafted message.** Turn it
off only when every client is your own code over a protected link.

`XBUFFER_FORCE_FULL_CHECK` runs the full check of whole messages and shared deltas on trusted links too; it is
on in builds without `NDEBUG` and under sanitizers.

## 5. Fuzzing

Receive code whose source changed since the last release is fuzzed for ten minutes per target under ASan and
UBSan, and a release ships only without findings ([RELEASING.md](RELEASING.md)). The targets are in
`tests/fuzz`:

| Entry point | Target |
| --- | --- |
| `load`, `reload` (full), `view` (bounds), `reload` (trusted, against the full check) | `fuzz_v2_wire`, `fuzz_wire_schemas`; `test_v2_fuzz` compares with an independent checker |
| `prepare` / `commit` | `fuzz_inplace_receive` |
| `apply_delta`, whose parse and patch stay in bounds on any bytes | `fuzz_delta_sync`; on big-endian hosts `fuzz_delta_wire_path` |
| `apply_sync` | `fuzz_shared_delta` |
| Versions of one add-only family | `fuzz_schema_family` |
| The handshake | `fuzz_schema_handshake` |
| `contrib/portable` | `fuzz_portable_reverse` |

Fixed-size messages are covered by `test_fixed_message`, which tries every outcome of their few checks. A
finding becomes an input in `tests/fuzz/regressions/`.
