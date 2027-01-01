# Testing

This document describes each test target, what it covers, and how to run it.

## Suites

| Target | Source | What it covers |
| ------ | ------ | -------------- |
| `test_openkv` (internal) | `tests/test_openkv.c` | CRC32 vectors and table, header and record encoding, golden fixture, truncation at every offset under strict and repair tail policies, short reads from the adapter, single-bit flips, crafted invalid records, open and create, path resolution faults, injected faults on each I/O call in open, put, remove, and compaction, poisoning after failed rollback or reopen, mutation calls refused inside `okv_foreach`, repair followed by a failed put, out-of-memory sweeps, temporary file and parent directory sync order (from the mock call log), attribute faults, sync failures poisoning the store under both sync policies, randomized model against the mock adapter |
| `test_openkv_api` | `tests/test_openkv_api.c` | Public API on real files: argument checks, status strings, round trip, sync-each-write, compaction and recovery on real files, I/O failure paths, UTF-8 file names, key length limits, randomized model with reopen and compaction. POSIX only: relative path after `chdir`, compaction through a symbolic link, leftover temporary file and temporary symbolic link, new store created with mode 0600 and permission bits 0600 and 0640 kept through compaction under umask 022, `FD_CLOEXEC` on the store descriptor, open over an existing store does not re-initialize it, a FIFO, a directory, and `/dev/null` at the store path are refused in both open modes and left unmodified |
| `test_R1_owner_group_compact` | `tests/test_R1_owner_group_compact.c` | POSIX only. Compaction fails when the store's owner or group cannot be preserved, with a mock attribute-apply failure and on real files with mismatched attributes and a faked refused `fchown` (EPERM for both, owner only, and group only, plus EINVAL for both). Checks the original file's inode, mode, owner, group, and bytes are unchanged, the temporary file is removed, the store stays usable, and a later compaction succeeds |
| `test_R2_compact_preserve` | `tests/test_R2_compact_preserve.c` | POSIX only. Successful compaction keeps the mode, owner, group, and live entries through reopen on the mock adapter and on a real file; uses a faked successful `fchown` and checks it receives the store's owner and group |
| `test_R4_fchown_matching_ids` | `tests/test_R4_fchown_matching_ids.c` | POSIX only. When the temporary file already has the store's owner and group and `fchown` is faked to fail with EPERM, compaction succeeds and keeps the mode, owner, group, and live entries through reopen |
| `test_openkv_stress` | `tests/stress_openkv.c` | Long randomized model on a real file: put, remove, get, sync, reopen, and compaction, with full-state verification |
| `fuzz_openkv` | `fuzz/fuzz_openkv.c` | libFuzzer harness on the in-memory adapter. Recovery mode checks strict and repair against an independent parser. Operation mode checks written bytes and reopen results against a model. It injects no I/O faults |
| `openkv_bench` | `bench/bench_openkv.c` | Benchmarks. Its CTest entry runs one pass as a smoke test |
| consumers | `tests/package/main.c`, `tests/package/main.cpp` | Installed package, C11 and C++11: put, get, remove, open, sync, and compact on a temporary file |

Real-file compaction is covered by `test_openkv_api` on every platform that
builds it, and by the POSIX-only compaction tests above. On Windows, which
refuses to replace an open file, the store handle is released before the
replace.

The POSIX-only API checks are guarded with `!defined(_WIN32)`. The compaction
ownership tests are separate POSIX-only targets and are not built on Windows.
The Windows adapter has its own code for path resolution, the temporary file,
attributes, and the regular-file check (`GetFileType`). Those paths are
compiled only on Windows.

The mock adapter records an ordered log of calls. Tests use it to check order,
for example that the temporary file is synced after its last write and before
the replace. A planted fault that skips a call would otherwise pass silently.

## Commands

Makefile (POSIX). It needs the openhash source tree at `OPENHASH_DIR`, default
`../openhash`:

```
make test                       # internal, API, and compaction suites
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
`OPENKV_BUILD_BENCHMARKS`, and `OPENKV_BUILD_FUZZER` as needed):

```
cmake -S . -B build -DCMAKE_PREFIX_PATH=<openhash prefix> \
      -DOPENKV_OPENHASH_SOURCE_DIR=<openhash source> \
      -DOPENKV_BUILD_STRESS=ON -DOPENKV_BUILD_BENCHMARKS=ON \
      -DOPENKV_WARNINGS_AS_ERRORS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

## Not covered

- Windows, macOS, MSVC, and 32-bit builds need to be built and run on those
  platforms. The Windows adapter in `src/platform_win32.c` is compiled only
  there. Its path resolution (`GetFullPathNameW`), temporary file (`CREATE_NEW`),
  attribute no-ops, and regular-file check (`GetFileType`) are not exercised by
  the POSIX runs.
- `GetFullPathNameW` does not resolve symbolic links on Windows, so compacting
  through a link there replaces the link.
- `O_EXCL` and `O_NOFOLLOW` on the temporary file are race defenses. A single
  process cannot show that they matter.
- `O_NONBLOCK` and `O_NOCTTY` on open are not shown to matter by any test.
- The sync failure tests inject failures through the mock adapter. They do not
  cause a real `fsync` or `FlushFileBuffers` failure, so the kernel's behavior
  after a failed sync is not exercised.
- The compaction ownership tests fake a refused `fchown`; no automated test uses
  two real accounts or exercises a real permission boundary. The usual test
  account cannot reach the case where ownership changes are refused.
- Power loss and kernel crashes are not tested. Fault injection simulates I/O
  errors, not crashes. An interrupted creation can leave an empty file at the
  store path; this is documented, not simulated.
- The fuzzer runs on the in-memory adapter only. The real file path is covered
  by the API and stress suites.
- Two stores open on one file are not tested, because openkv does not lock
  files. Such stores overwrite each other.
- The CI workflow is not checked by any script in this repository.
