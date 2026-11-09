# Testing

This document lists what each test covers and the commands that run it. The
numbers come from runs on the machine described in `docs/BENCHMARKS.md`.

## Suites

| Target | Source | What it checks |
| ------ | ------ | -------------- |
| `test_openkv` (internal) | `tests/test_openkv.c` | CRC32 vectors, header and record encoding, golden fixture, every-offset truncation under strict and repair, every single-bit flip, crafted invalid records, open and create, injected faults on each I/O call in open, put, remove, and compaction, out-of-memory sweeps, random mock model |
| `test_openkv_api` | `tests/test_openkv_api.c` | Public API on real files: argument checks, status strings, round trip, sync-each-write, compaction on a real file, recovery on a real file, I/O failure paths, UTF-8 file names, key length limits, randomized model with reopen and compaction |
| `test_openkv_stress` | `tests/stress_openkv.c` | Long randomized model on a real file: put, remove, get, sync, reopen, and compaction, with full-state verification |
| `fuzz_openkv` | `fuzz/fuzz_openkv.c` | libFuzzer harness on the in-memory adapter. Recovery mode checks strict and repair against an independent parser. Operation mode checks written bytes and reopen results against a model |
| `openkv_bench` | `bench/bench_openkv.c` | Benchmarks. Its CTest entry runs a single pass as a smoke test |
| consumers | `tests/package/main.c`, `main.cpp` | Installed package, C11 and C++11, performs put, get, remove, open, sync, and compact on a temporary file |

Real-file compaction is in `test_openkv_api`. It runs on every platform CI
covers, including Windows, which refuses to replace an open file. That is the
case the store-handle release before replace protects against.

## Commands

Makefile (POSIX, needs the openhash source tree at `OPENHASH_DIR`, default
`../openhash`):

```
make test                       # internal suite, API suite
make stress                     # stress run, STRESS_ARGS="seed steps"
make bench BENCH_RUNS=5         # benchmarks, runs 1 to 100
make fuzz FUZZ_TIME=10          # libFuzzer, needs clang
make consumer                   # C11 and C++11 consumers
make memcheck                   # valgrind on both suites
make sanitize                   # ASan and UBSan, clean tree first
make werror                     # warnings-as-errors build of every target
make format-check               # clang-format, no changes
make tidy                       # clang-tidy on every source file
```

CMake (`-DOPENKV_BUILD_TESTS=ON`, plus `OPENKV_BUILD_STRESS`,
`OPENKV_BUILD_BENCHMARKS`, `OPENKV_BUILD_FUZZER` as needed):

```
cmake -S . -B build -DCMAKE_PREFIX_PATH=<openhash prefix> \
      -DOPENKV_OPENHASH_SOURCE_DIR=<openhash source> \
      -DOPENKV_BUILD_STRESS=ON -DOPENKV_BUILD_BENCHMARKS=ON \
      -DOPENKV_WARNINGS_AS_ERRORS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

## Results on the development machine

The machine is Gentoo Linux, kernel 6.18.48, GCC 15.3.0, Clang 22.1.8, ext4
on NVMe, 8 CPUs, 15.9 GiB RAM.

| Command | Result |
| ------- | ------ |
| `make test` | internal suite: 45,076 checks passed; API suite: 4,556 checks passed |
| `make stress` (default seed `0x9e3779b9`, 20,000 steps) | passed |
| `make stress` (seed `0x12345678`, 200,000 steps) | passed |
| `make werror` | passed with `-Werror` on every target, no warnings |
| `make sanitize` (ASan and UBSan, `-fno-sanitize-recover`) | passed, no reports |
| `make memcheck` (valgrind, `--leak-check=full --error-exitcode=1`) | 0 errors on both suites |
| `make fuzz` (clang, ASan and UBSan) | 30 seconds, 117,412 runs, no failures. A later 11-second run had 89,853 runs, no failures |
| `make consumer` | C11 and C++11 consumers pass |
| `make format-check` | passed |
| `make tidy` | passed on all POSIX sources |
| CMake GCC Release, all tests, warnings as errors | 4 of 4 CTest tests pass |
| CMake Clang Release, all tests and fuzzer target, warnings as errors | 4 of 4 CTest tests pass |
| Installed package, `find_package(openkv)` consumers | both consumers pass |

## Breakage checks

Each new check was broken once to confirm it fails, then restored. Each restored
file was compared with its backup byte for byte.

| Break | Expected | Observed |
| ----- | -------- | -------- |
| Compaction does not close the store handle before replace | failure | `make test` fails (the mock replace refuses an open target) |
| Parent directory sync after create removed | failure | `make test` fails, the targeted fault-injection check at `tests/test_openkv.c` reports `OKV_IO_ERROR` expected |
| CRC32 final xor removed | failure | `make test` fails |
| Compaction skips the replace | failure | `make test` fails at `tests/test_openkv.c` with an unexpected file size |

The API suite was not run separately against the replace break, because the
internal suite stopped the run first.

## What the tests do not cover

- Windows, macOS, MSVC, and 32-bit builds are not built or run on this machine.
  CI covers them, but those CI runs have not been observed.
- Power-loss and kernel crash behavior are not tested. The fault injection
  simulates I/O failures, not crashes.
- The fuzzer runs with the in-memory adapter only. The real file path is covered
  by the API and stress suites.
