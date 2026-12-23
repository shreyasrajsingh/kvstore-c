# kvstore-c

A lightweight, crash-safe embedded key-value storage engine written in **C11**, backed by an append-only Write-Ahead Log (WAL), IEEE 802.3 CRC32 integrity checksums, an auto-resizing in-memory hash index, and atomic log compaction.

## Features

- **Crash-Safe Write-Ahead Log:** Every `PUT` and `DEL` record is framed with a 32-bit CRC checksum (`[crc32][op][key_len][val_len][key][value]`) and flushed on write.
- **Corrupt Tail Truncation:** On reopen, `kv_open` sequentially validates checksums and automatically truncates partial/corrupted trailing bytes left by interrupted writes.
- **Dynamic Hash Index:** FNV-1a chaining hash table that doubles capacity automatically when load factor exceeds `0.5`.
- **Atomic Compaction:** `kv_compact` writes only live keys to a temporary `.compact` file, calls `fsync`, and atomically `rename()`s it over the active WAL to reclaim dead space from overwrites and tombstones.
- **Zero External Dependencies:** Compiles cleanly with `-std=c11 -Wall -Wextra -Werror`.

## Quickstart

```bash
git clone https://github.com/shreyasrajsingh/kvstore-c.git
cd kvstore-c

make all
make test
```

### CLI Usage

```bash
./build/kvstore demo.wal put service auth-api
./build/kvstore demo.wal get service
./build/kvstore demo.wal keys
./build/kvstore demo.wal keys serv
./build/kvstore demo.wal stats
./build/kvstore demo.wal del service
./build/kvstore demo.wal compact
```

## On-Disk Binary Record Layout

```text
+------------+--------+------------+------------+----------+------------+
| CRC32 (4B) | Op(1B) | KeyLen(4B) | ValLen(4B) | Key (...) | Value (...)|
+------------+--------+------------+------------+----------+------------+
```

- **Op:** `1` (`PUT`), `2` (`DEL` tombstone)
- **CRC32:** Computed across `[Op .. Value]` in little-endian framing.

## License

[MIT](LICENSE)
