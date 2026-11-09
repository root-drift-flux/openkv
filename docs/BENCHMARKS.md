# Benchmarks

These numbers were measured by `bench/bench_openkv.c` on one development
machine. They are not a performance guarantee for other hardware.

## Environment

- CPU: Intel Core Ultra 7 256V, 8 logical CPUs
- Memory: 15.9 GiB
- OS: Gentoo Linux, kernel 6.18.48
- Compiler: GCC 15.3.0, `-std=c11 -O2 -g`, optimization enabled
- Filesystem: ext4 on NVMe (`/dev/nvme0n1p2`). `/tmp` is on the same ext4
  root filesystem, not tmpfs. The benchmark creates and removes its files in the
  directory it runs from, which is `build/`.
- Runs: 5 per benchmark, median reported

Other load on the machine was not controlled, and no CPU pinning was used.

## Command

```
make bench BENCH_RUNS=5
```

The runner accepts 1 to 100 runs. CTest runs it with one pass as a smoke test.

## Results

| Benchmark | Median ms | Operations | ns per operation | MB/s |
| --------- | --------: | ---------: | ---------------: | ---: |
| put_sequential_10k (manual sync) | 4.622 | 10,000 | 462 | 43.3 |
| put_sequential_100k (manual sync) | 51.007 | 100,000 | 510 | 39.2 |
| replay_10k | 4.717 | 10,000 records | 472 | 42.4 |
| replay_100k | 50.385 | 100,000 records | 504 | 39.7 |
| get_hit_100k (after open) | 2.452 | 100,000 | 24.5 | n/a |
| get_miss_100k (after open) | 2.250 | 100,000 | 22.5 | n/a |
| remove_compact_100k | 47.936 | 1 cycle | 47,935,724 per cycle | 20.9 |
| explicit_sync_100 | 3.438 | 100 syncs | 34,375 per sync | n/a |

What each row measures:

- `put_sequential`: one `okv_put` per key with 7-byte keys and manual sync, on
  a new file. MB/s is the final file size divided by the time.
- `replay`: `okv_open` of an existing file with 10,000 or 100,000 PUT records.
  Only the open is timed. MB/s is the file size divided by the time.
- `get_hit` and `get_miss`: `okv_get` on a store of 100,000 keys, after open.
  Key strings are built before timing starts.
- `remove_compact_100k`: 50,000 `okv_remove` calls followed by one
  `okv_compact`, on a store of 100,000 keys. One cycle is one operation.
- `explicit_sync_100`: 100 `okv_sync` calls after 10,000 unsynced puts. The
  first call flushes that batch. The remaining calls sync a clean file, so this
  row mostly measures the cost of `fsync` on a file with no new data. It depends
  heavily on the filesystem and the drive's cache behavior.

## Caveats

- The explicit sync numbers are specific to this ext4 on NVMe setup. A different
  filesystem, a virtual disk, or a macOS system will give different results.
  macOS `fsync` does not flush the drive cache, so its timings are not
  comparable to Linux durable writes.
- These are single-threaded timings. openkv is not thread-safe.
- The benchmark has not been run on Windows, macOS, or 32-bit builds.
