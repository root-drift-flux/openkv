# Testing

This document lists what each test covers and the commands that run it. The
numbers come from runs on the machine described in `docs/BENCHMARKS.md`.

## Suites

| Target | Source | What it checks |
| ------ | ------ | -------------- |
| `test_openkv` (internal) | `tests/test_openkv.c` | CRC32 vectors and every table entry, header and record encoding, golden fixture, every-offset truncation under strict and repair, short reads from the adapter, every single-bit flip, crafted invalid records, open and create, path resolution faults, injected faults on each I/O call in open, put, remove, and compaction, reopen and rollback poisoning, repair followed by a failed put, out-of-memory sweeps, the temporary file sync and parent directory sync order from the call log, attribute faults, random mock model |
| `test_openkv_api` | `tests/test_openkv_api.c` | Public API on real files: argument checks, status strings, round trip, sync-each-write, compaction on a real file, recovery on a real file, I/O failure paths, UTF-8 file names, key length limits, randomized model with reopen and compaction. POSIX only: relative path after chdir, compaction through a symbolic link, leftover temporary file and temporary symbolic link, permission bits 0600 and 0640 under umask 022, FD_CLOEXEC on the store descriptor, open over an existing store does not re-initialize it |
| `test_openkv_stress` | `tests/stress_openkv.c` | Long randomized model on a real file: put, remove, get, sync, reopen, and compaction, with full-state verification |
| `fuzz_openkv` | `fuzz/fuzz_openkv.c` | libFuzzer harness on the in-memory adapter. Recovery mode checks strict and repair against an independent parser. Operation mode checks written bytes and reopen results against a model |
| `openkv_bench` | `bench/bench_openkv.c` | Benchmarks. Its CTest entry runs a single pass as a smoke test |
| consumers | `tests/package/main.c`, `main.cpp` | Installed package, C11 and C++11, performs put, get, remove, open, sync, and compact on a temporary file |

Real-file compaction is in `test_openkv_api`. It runs on every platform CI
covers, including Windows, which refuses to replace an open file. That is the
case the store-handle release before replace protects against.

The POSIX-only API checks are guarded with `!defined(_WIN32)`. They have not
been run on Windows, and the Windows adapter code for path resolution, the
temporary file, and attributes has not been compiled here (see below).

The mock adapter records an ordered log of calls. Tests use it to check order
(for example, the temporary file is synced after its last write and before the
replace), which a planted fault that skips a call would otherwise pass silently.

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

The machine is Gentoo Linux (musl), kernel 6.18.48, GCC 15.3.0, Clang 22.1.8,
ext4 on NVMe, 8 CPUs, 15.9 GiB RAM. The results below are from the tree at
`fadbcb7`.

| Command | Result |
| ------- | ------ |
| `make test` (`WERROR=1`) | internal suite: 46,217 checks passed; API suite: 4,865 checks passed |
| `make stress` (default seed `0x9e3779b9`, 20,000 steps) | passed |
| `make stress` (seed `0x12345678`, 200,000 steps) | passed |
| `make werror` | passed with `-Werror` on every target, no warnings |
| `make sanitize` (ASan and UBSan, `-fno-sanitize-recover`) | passed, no reports |
| `make memcheck` (valgrind, `--leak-check=full --error-exitcode=1`) | 0 errors on both suites |
| `make fuzz FUZZ_TIME=10` (clang, ASan and UBSan) | 74,051 runs in 11 seconds, no failures |
| `make consumer` | C11 and C++11 consumers pass |
| `make format-check` | passed |
| `make tidy` | passed on all POSIX sources. `platform_win32.c` is not checked (see below) |
| CMake GCC Release, all tests, warnings as errors | 4 of 4 CTest tests pass |
| CMake Clang Release, all tests and fuzzer target, warnings as errors | 4 of 4 CTest tests pass |
| Installed package, `find_package(openkv)` consumers | both consumers pass |

Every commit from `809d8f0` to `fadbcb7` was built from a fresh clone with
`make WERROR=1 test` and `make format-check`. All passed. The commit
`2f5d05a` has a message that says 150 table entries pass the earlier suite
when one is changed. The measured count is 169 of 256. The message cannot be
amended without rewriting history.

## Breakage checks

Each new check was broken once to confirm it fails, then restored. The breaks
were made in a copy of the tree, so the working tree was never left broken.

| Break | Expected | Observed |
| ----- | -------- | -------- |
| Store keeps the relative path after open | failure | chdir check: a same-named file in the other directory is changed |
| Same, chdir test disabled | failure | symlink check: the link is replaced |
| Path resolution never called | failure | open check fails |
| Created file not removed after resolution failure | failure | `!okv_mock_file_exists` fails |
| Unlink of a leftover removed | failure | compaction over a leftover fails |
| Truncate-open that follows symbolic links | failure | the victim file bytes change |
| Mock truncate-open fails on a leftover | failure | leftover check fails |
| `O_EXCL` and `O_NOFOLLOW` dropped, unlink kept | not detected | no single-process test can tell (see below) |
| `O_CLOEXEC` dropped | failure | FD_CLOEXEC check fails |
| Apply-attributes step skipped | failure | `okv_compact` reports OK where `IO_ERROR` is expected |
| `fchmod` removed | failure | mode check: 0600 instead of 0640 |
| Read of attributes returns fixed 0644 | failure | mode check fails |
| Read-attributes step skipped | failure | `okv_compact` reports OK where `IO_ERROR` is expected |
| Temporary file sync replaced with `OKV_OK` | failure | sync-order check on the call log |
| Failed parent directory sync reported as OK | failure | `okv_compact` returns OK where `IO_ERROR` is expected |
| Parent directory sync skipped | failure | sync-order check on the call log |
| Parent directory sync moved before the replace | failure | sync-order check on the call log |
| Reopen failure after compaction does not poison | failure | write count changes after refused put |
| Repair does not update `file_size` | failure | byte size after rolled-back put |
| Remove rollback truncate failure does not poison | failure | `okv_remove` succeeds where `IO_ERROR` is expected |
| Short reads not retried | failure | strict open at chunk size 1 fails |
| One CRC table entry changed (entry 0) | failure | single-byte CRC check |
| `O_EXCL` dropped from the create | failure | `okv_size` is 0 after reopen |
| Compaction skips the replace | failure | `make test` fails at an unexpected file size (earlier round) |
| Compaction does not close the handle before replace | failure | mock replace refuses an open target (earlier round) |
| Parent directory sync after create removed | failure | targeted fault check reports `OKV_IO_ERROR` expected (earlier round) |
| CRC32 final xor removed | failure | `make test` fails (earlier round) |

CRC table scan. Each of the 256 table entries was changed in turn. The suite
from before the CRC commit passed for 169 of the 256 changes. The new suite
failed for all 256.

## What the tests do not cover

- Windows, macOS, MSVC, and 32-bit builds are not built or run on this machine.
  There is no MinGW toolchain here, so `src/platform_win32.c` is not compiled.
  Its path resolution (`GetFullPathNameW`), temporary file (`CREATE_NEW`), and
  attribute no-ops are unverified. CI covers these platforms, but those CI runs
  have not been observed.
- Windows does not resolve symbolic links with `GetFullPathNameW`, so compacting
  through a link on Windows replaces the link. This is not verified on Windows.
- `O_EXCL` and `O_NOFOLLOW` on the temporary file are race defenses. A single
  process cannot show that they matter, so dropping them is not detected.
- Copying the owner and group, and the fallback that reduces the mode when
  ownership cannot be restored, are not tested. The test account cannot create
  the situation where ownership changes are refused.
- Power-loss and kernel crash behavior are not tested. The fault injection
  simulates I/O failures, not crashes.
- The fuzzer runs with the in-memory adapter only. The real file path is covered
  by the API and stress suites.
- Two stores open on one file are not tested because openkv does not lock files.
  The documented behavior is that they overwrite each other.
