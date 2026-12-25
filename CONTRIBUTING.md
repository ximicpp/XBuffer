# Contributing

Open a pull request into `main`. For a security problem follow [SECURITY.md](SECURITY.md) instead of opening an issue.

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DXBUFFER_CXX_STANDARD=20
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure      # one test: -R test_containers
```

This needs only a C++20 compiler ([docs/BUILD_AND_PLATFORMS.md](docs/BUILD_AND_PLATFORMS.md)). The C++26 reflection build
(`-DXBUFFER_CXX_STANDARD=26`) needs GCC 16 or the P2996 Clang and CMake 3.30;
`git submodule update --init external/typelayout` adds the test that compares its layout rules with TypeLayout.
`tools/local_validate.sh` runs what a change needs before it is merged ([docs/PERF_GATE.md](docs/PERF_GATE.md)).

## Tests

- Every `tests/test_*.cpp` is a program whose `main()` returns 0 or 1. If it has no `try` or `catch` of its own, add its
  name to the list "Without exceptions" in `tests/CMakeLists.txt`.
- What must not compile is a case in `tests/refused/`, with its error in `tests/CMakeLists.txt`.
- Changes to the wire format, the schema or receive code need tests with malformed input, and a fuzz run
  ([docs/RELEASING.md](docs/RELEASING.md) section 3.1).

## Code

- PascalCase classes, snake_case functions, `mPascalCase` members, UPPER_SNAKE_CASE constants, namespace `xbuffer`.
- A new experimental add-on goes into `experimental/`. No header in the root includes `experimental/` or `contrib/`.
- English only, in code, comments and documents, with no CJK characters in text files.
- A file header says in at most 10 lines what the header provides and which document has the details. Usage examples belong
  in the documents.
- A comment says what the code is and why it has this shape, not what it used to be. Labels that documents define stay, such as
  the T, M, P and R entries of the [threat model](docs/V2_THREAT_MODEL.md).
- Keep comments that explain a performance shape, with the reason and the measurement: nothing else stops a later cleanup from
  undoing it.
