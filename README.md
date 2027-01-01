# openkv

openkv is a persistent string-to-int store written in C11. Each live entry is
kept in memory, and every change is appended to a log file that is replayed on
open. It is built on [openhash](https://github.com/root-drift-flux/openhash)
v2.0.0.

Version: 1.2.0. Public API: `openkv.h`.

## Example

```c
#include <stdio.h>
#include <openkv.h>

int main(void)
{
    struct okv_options options;
    struct openkv *store = NULL;
    int value = 0;

    options.create_if_missing = 1;
    options.tail_policy = OKV_TAIL_STRICT;
    options.sync_policy = OKV_SYNC_MANUAL;

    if (okv_open("counters.kv", &options, &store) != OKV_OK) {
        return 1;
    }
    (void)okv_put(store, "visits", 42);
    if (okv_get(store, "visits", &value) == OKV_OK) {
        printf("visits = %d\n", value);
    }
    (void)okv_sync(store);
    okv_close(store);
    return 0;
}
```

## API summary

- `okv_open` opens or creates a store. Options may be `NULL` for defaults.
- `okv_put`, `okv_get`, `okv_remove` operate on NUL-terminated keys. The empty
  key is valid. Keys are at most `OKV_MAX_KEY_LENGTH` bytes (1 MiB).
- `okv_sync` flushes the log to disk. `okv_close` does not sync implicitly.
- `okv_compact` rewrites the log to contain only live entries.
- `okv_size` and `okv_foreach` report the live entries.

Each function's contract is documented in `openkv.h`. Statuses are listed there
too, and `okv_status_string` returns a readable name for each.

## Building

The library needs the openhash v2.0.0 source tree for its tests, and the
installed package for the library itself.

CMake:

```
cmake -S . -B build -DCMAKE_PREFIX_PATH=<openhash prefix>
cmake --build build
cmake --install build --prefix <install prefix>
```

To build the tests, set `-DOPENKV_BUILD_TESTS=ON` and
`-DOPENKV_OPENHASH_SOURCE_DIR=<openhash source tree>` (or place openhash next to
this directory). See `docs/TESTING.md`.

Makefile:

```
make OPENHASH_DIR=../openhash test
```

The Makefile builds into `build/` and needs GCC or Clang, `ar`, and, for the
optional targets, clang-format, clang-tidy, valgrind, and clang with libFuzzer.

## Installed package

After installing, a consumer can use:

```cmake
find_package(openkv 1.0 CONFIG REQUIRED)
target_link_libraries(app PRIVATE openkv::openkv)
```

The consumer example is in `tests/package/`. Installing with
`OPENKV_USE_FETCHCONTENT` installs the library and header but not the CMake
package files. See `CMakeLists.txt`.

## Durability and limits

- A failed sync poisons the store: later writes, removes, syncs, and compaction
  return `OKV_IO_ERROR`. Reopen the file to see what it holds.
- The default sync policy is manual. Writes that were not followed by
  `okv_sync` may be lost in a crash. A reopen then sees a valid prefix of the
  log.
- Compaction is atomic with respect to the file path on POSIX and Windows. The
  full behavior, including failure cases, is in `docs/DESIGN.md`.
- On POSIX a new store is created with mode 0600, subject to the umask; an
  existing store keeps its permissions through compaction.
- On POSIX, compaction fails with `OKV_IO_ERROR` if the store's owner or group
  cannot be preserved; the original file, its permissions and contents stay
  unchanged and the store remains usable. In practice, someone who is not the
  owner of a shared store usually cannot compact it: the owner or root has to,
  or someone who can keep both the owner and the group. See `docs/DESIGN.md`
  for why.
- An interrupted creation can leave an empty file at the store path. Later
  opens report `OKV_CORRUPT` until the file is removed.
- Calling `okv_put`, `okv_remove`, or `okv_compact` from an `okv_foreach`
  callback returns `OKV_INVALID_ARGUMENT`. `okv_close` from a callback is held
  until the traversal returns.
- macOS `fsync` does not flush the drive's write cache. Windows does not sync the
  parent directory after creating a file.
- A store is not thread-safe.
- There is no file lock. Two stores open on the same file, in one process or
  several, overwrite each other's records, and a put that returned `OKV_OK` can
  be lost. Open each file with one store at a time. Locking is not provided.
- Compaction reserves the name `<path>.tmp`. Any existing entry there is
  removed, and a symbolic link there is removed without touching its target.
- The store path is resolved before the file is opened, and the handle and
  every later operation use that resolved path, so a later `chdir` does not
  move the store. On POSIX the resolved path is opened without following a
  symbolic link, so a link put there after resolution is refused instead of
  followed.

## Needs improvement

- An interrupted creation can leave an empty file at the store path; later opens report `OKV_CORRUPT` until it is removed. Reinitializing short existing files was rejected to avoid overwriting unrelated data.
- On POSIX the resolved path is opened without following a symbolic link, so a link swapped in after resolution cannot redirect compaction. An attacker who can write in the resolved directory can still replace the file itself between resolution and open.
- Windows ACLs are not copied on compaction; the compacted file gets the ACL it inherits from its directory.
- Windows-only adapter code and some failure paths are validated by CI or inspection, not on the development machine.

## Documentation

- `docs/DESIGN.md`: file format, recovery, rollback, compaction, durability.
- `docs/TESTING.md`: test suites, commands, results, and breakage checks.
- `docs/BENCHMARKS.md`: measured numbers and the environment they came from.

## License

openkv is released into the public domain under the Unlicense. See `LICENSE`.

## Status

All CI jobs pass: Linux GCC and Clang, macOS, Windows MSVC, and 32-bit Linux. The local gate, sanitizers, Valgrind, and stress also pass. Fuzzing is a bounded 60-second CI job; a long overnight campaign has not been recorded.
