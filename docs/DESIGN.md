# openkv design

openkv is a persistent string-to-int store in C11. It keeps every live entry in
an in-memory openhash map and records each change in an append-only log file.
On open, the log is replayed to rebuild the map.

## Storage model

- The file is a 13-byte header followed by zero or more records.
- A PUT record sets or updates a key. A REMOVE record deletes a key.
- The in-memory map is the source of truth for reads. The file is the source
  of truth after a reopen.
- Compaction rewrites the file as a header plus one PUT record per live key.

## On-disk format (version 1)

All multi-byte integers are little-endian. Values are two's-complement int32
stored in 4 bytes. Keys are raw bytes with no NUL terminator.

### Header (13 bytes)

| Offset | Size | Field                              |
| ------ | ---- | ---------------------------------- |
| 0      | 8    | magic ASCII bytes `OPENKV01`       |
| 8      | 4    | `version` uint32 LE, must be `1`   |
| 12     | 1    | `flags` uint8, must be `0`         |

Any other magic, version, or flags value, and any file shorter than 13 bytes,
is `OKV_CORRUPT`. This holds under the repair policy too.

### Record

| Offset    | Size    | Field                                              |
| --------- | ------- | -------------------------------------------------- |
| 0         | 1       | type: `0x01` PUT, `0x02` REMOVE                    |
| 1         | 4       | key_len uint32 LE, 0 to `OKV_MAX_KEY_LENGTH`       |
| 5         | 4       | value int32 LE, must be 0 for REMOVE               |
| 9         | key_len | raw key bytes                                      |
| 9+key_len | 4       | CRC32 uint32 LE                                    |

Rules:

- `key_len > OKV_MAX_KEY_LENGTH` is corrupt. `OKV_MAX_KEY_LENGTH` is 1048576.
- A REMOVE with a nonzero value is corrupt.
- An empty key (`key_len == 0`) is valid.
- Records are contiguous. A valid file ends exactly at a record boundary.
- During replay, a REMOVE for an absent key is a valid no-op. The public
  `okv_remove` still returns `OKV_NOT_FOUND` and appends nothing in that case.
- The record size is `9 + key_len + 4` bytes, computed with checked arithmetic.

### CRC32

CRC32 is the IEEE 802.3 reflected polynomial `0xEDB88320`, with initial value
`0xFFFFFFFF` and final xor `0xFFFFFFFF`. This is the standard zlib CRC32. It is
computed over bytes from the type byte through the end of the key, which is
`9 + key_len` bytes. The check value for ASCII `123456789` is `0xCBF43926`.

The committed fixture `tests/fixtures/golden.kv` was produced by the
implementation and was cross-checked against Python's `zlib.crc32`.

## Open and replay

1. Validate the header. A missing file returns `OKV_NOT_FOUND` unless
   `create_if_missing` is set, in which case a new file is created with a synced
   header and the parent directory is synced.
2. Replay records from offset 13. Each record is read in full, its CRC is
   verified, and then it is applied to the map.
3. Track the offset of the last valid record boundary.

Tail policies:

- `OKV_TAIL_STRICT`: any invalid or truncated record makes open fail with
  `OKV_CORRUPT`. The partially built map is freed and no entries are returned.
- `OKV_TAIL_REPAIR`: the file is truncated to the last valid record boundary and
  synced. Only the tail after the valid header is affected. If the truncate or
  sync fails, open returns `OKV_IO_ERROR`.

Open allocates everything it needs before creating a file. If the map or a
buffer cannot be allocated, open returns `OKV_OUT_OF_MEMORY` and no file is
left behind.

### Path resolution

Before the file is opened, the store resolves its path to an absolute path and
keeps that path for the rest of its life. The handle is opened on that resolved
path, and the temporary file, the replace, the reopen, and the parent directory
sync all use it, so the path the caller passed cannot redirect a later
operation.

- On POSIX, `realpath` resolves the path, so a symbolic link is followed. When
  the final component does not exist yet, the directory it would be created in
  is resolved and the component is appended, so a store created through a
  missing path and a later open of it agree on one path. The store then
  compacts the link's target and leaves the link in place.
- On POSIX the resolved path is opened with `O_NOFOLLOW`, so a symbolic link
  placed there after resolution is refused rather than followed. What remains
  is an attacker who can write in the resolved directory: they can replace the
  file itself between resolution and open.
- On Windows, `GetFullPathNameW` makes the path absolute. It does not resolve
  symbolic links or junctions, so compacting through a link on Windows
  replaces the link. This is not verified on Windows.
- If resolution fails, open returns before anything is touched: no file is
  created and an existing file is left exactly as it was.

## Writes and rollback

`okv_put` builds the record, updates the map, and then appends the record.

- If the map update fails with out-of-memory, nothing was appended and the map
  is unchanged, so the file and map are unchanged.
- If the append fails, the file is truncated back to its previous size and the
  map entry is restored to its old value, or removed if the key was new. The
  store remains usable.
- If that truncate or the map restore fails, the store is poisoned. Writes,
  compaction, and sync then return `OKV_IO_ERROR`. Reads stay safe.
- A failed sync poisons the store, under either sync policy. With
  `OKV_SYNC_EACH_WRITE`, a sync failure returns `OKV_IO_ERROR` after the
  complete record is in the file; the map keeps the new value, and the store is
  poisoned. A later `okv_sync`, put, remove, or compaction returns
  `OKV_IO_ERROR` without calling the adapter. Reads still work.
- The poison is not cleared by a retry. After a failed sync the file's durable
  contents are unknown. A new open replays what the file holds.

## Compaction

`okv_compact` does the following:

1. Write a temporary file `<path>.tmp` containing the header and one PUT record
   per live key, in map iteration order. Sync it.

   The name `<path>.tmp` is reserved by the store. Any entry already there is
   removed first, so a leftover file is replaced. A leftover symbolic link is
   removed as a link and its target is not touched. The new file is then
   created exclusively (`O_EXCL` with `O_NOFOLLOW` on POSIX, `CREATE_NEW` on
   Windows).
2. Close the store's file handle. This is done on every platform, because
   Windows refuses to replace an open file.
3. Replace the store path with the temporary file (`MoveFileExW` on Windows,
   `rename` on POSIX).
4. Reopen the store at the path.

The record order in the compacted file is not fixed. openhash seeds each map
with random bytes, so its iteration order differs between runs. Two compactions
of the same data can therefore write the same records in a different order and
produce different bytes. Each file holds one PUT per live key, and replaying
either one gives the same map. The tests check compacted files by size and by
the values they hold, not by their bytes.

### Permissions and ownership

Compaction must not change who can read or write the store.

- The store's permission bits and owner are read before the temporary file is
  created. If that read fails, compaction fails and no temporary file exists.
- On POSIX, a new store file is created with mode 0600 (subject to the umask).
- On POSIX, the temporary file is created exclusively with mode 0600. Its owner
  and group are then set to the store's (`fchown`), and its mode is set to the
  store's rwx bits (`fchmod`). Both happen before any byte is written, so the
  file is never more permissive than the store while it is being written.
- Setuid, setgid, and sticky bits are not copied.
- If the store's owner or group cannot be preserved (a user who is not root
  changing to an owner or group they do not belong to), compaction fails with
  `OKV_IO_ERROR` before replacement; the temporary file is removed, and the
  original file, its permissions, and its contents are unchanged and the store
  remains usable. Reducing the mode to the bits that owner, group, and other
  share is not safe: a 0660 store compacted by another member of its group
  would become mode 0000 under the owner of the temporary file, so the reopen
  fails, the store is poisoned, and only root can open it until someone runs chmod.
  Failing before replacement avoids that lockout and keeps the original file
  and store usable.
- If applying the attributes fails, compaction fails, the temporary file is
  removed, and the original is kept.
- On Windows, ACLs are not copied. The attribute read reports zero and the apply
  does nothing. The compacted file gets the ACL it inherits from its directory,
  so a custom ACL on the store is lost after compaction. This is not verified on
  Windows.

Failure handling:

- Failure before the store handle is closed (writing, syncing, or closing the
  temporary file): the temporary file is removed. The store handle was never
  released, so the original bytes and map are unchanged.
- Failure of the replace itself: the temporary file is removed and the original
  file is reopened. The store stays usable if the reopen succeeds.
- Failure to reopen after a successful replace: the store is poisoned. The
  compacted file is in place on disk, and a new open of the path sees it.

## Durability

- `okv_sync` calls `fsync` on POSIX and `FlushFileBuffers` on Windows.
- New files are synced and then their parent directory is synced on POSIX, so
  the directory entry is durable.
- On Windows, the parent directory sync is a no-op. Directory entry durability
  is not guaranteed there.
- On macOS, `fsync` does not flush the drive's write cache. openkv does not
  use `F_FULLFSYNC`. Durability on macOS is therefore weaker than on Linux.
- With `OKV_SYNC_MANUAL` (the default), a crash can lose writes that were not
  followed by `okv_sync`. A reopen then sees a valid prefix of the log.
- A failed sync poisons the store rather than being retried. On Linux, after
  `fsync` fails the kernel may drop the unwritten pages and report the error
  only once, so a later sync can succeed without the data having reached the
  disk. The store does not treat such a later success as proof of durability.

## Platform adapter

The core code talks to the file system only through `struct okv_io_ops` and a
`struct okv_file` value type. Adapters are selected at build time.

- Every POSIX `open` sets `O_CLOEXEC`, so child processes do not inherit the
  store's descriptor.
- `src/platform_posix.c` uses `open`, `pread`, `pwrite`, `fsync`, `ftruncate`,
  `rename`, `fstat`, and `realpath`, with loops for `EINTR` and short transfers.
- `src/platform_win32.c` uses `CreateFileW`, overlapped reads and writes,
  `FlushFileBuffers`, `SetEndOfFile`, `MoveFileExW`, and `GetFullPathNameW`.
  Paths are converted from UTF-8 to UTF-16.
- `src/mock_io.c` is an in-memory adapter used by the tests and the fuzzer. It
  supports fault injection per operation, partial writes, short reads, and
  Windows-style replace semantics that refuse to replace an open file.

The public header `openkv.h` contains no test hooks. Test hooks live in
`src/openkv_internal.h` and are compiled only with `OPENKV_TESTING`.

## Concurrency

A store is not thread-safe. Callers must serialize access to a store.

There is no file lock, and openkv does not add one. Two stores open on the same
file, in one process or several, do not see each other's writes. Each appends
to the log at its own idea of the end of the file, so their records overwrite
each other. A put that returned `OKV_OK` can be lost this way, and compaction by
one store can replace the file under the other. Open each file with one store at
a time. Other processes must not write to the file while a store is open.
