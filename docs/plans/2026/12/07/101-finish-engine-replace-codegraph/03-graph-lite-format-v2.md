# 03 — graph-lite: format v2, mmap load, fuzz, crash consistency

> Part of [overview.md](overview.md). Depends on: 01 (ADR 0007), 02. Blocks: 12.
> Owner agent: `graph-lite-dev`. Area: `graph-lite/src/persistence*`, `graph-lite/third_party/`, `tests/graph-lite/`.

**Vocabulary ban applies** (see [02](02-graph-lite-csr-storage.md)). Say file,
section, block, segment — never workspace/document/symbol.

## Why

Load reads the whole file with `fread`, decodes, rebuilds via `restore_node/edge`
(`graph-lite/src/persistence_decode.cpp`); spec §5.2 wants near-zero-parse mmap.
Spec §5.3 + `docs/graph-lite/persistence.md` testing table require reader fuzzing and
crash consistency — not built. Fixture `tests/graph-lite/fixtures/persistence_v2.bin`
is referenced nowhere.

## Files

- `graph-lite/src/persistence.{hpp,cpp}`, `persistence_encode.cpp`, `persistence_decode.cpp`,
  `persistence_hash.cpp` (FNV-1a → xxh3-64). Keep `persistence_replace*.cpp` (atomic
  replace is correct; do not touch).
- New: `src/mapped_file.{hpp,cpp}` — RAII mmap (POSIX `mmap`/`munmap`, Windows
  `CreateFileMapping`/`MapViewOfFile`), `madvise` per section.
- New: `graph-lite/third_party/xxhash/` (BSD-2, header + LICENSE) — the only vendored
  file in graph-lite; boundary guard must still pass.
- `docs/graph-lite/persistence.md` — rewrite for v2 byte layout.
- `tests/graph-lite/fuzz/` — libFuzzer targets.

## Format (ADR 0007)

Header 64 B (`GLGF`, v2, flags, section count, size, xxh3) → section table
`{kind, flags(bit0 REQUIRED), offset, length, elem_size, count, xxh3}` → sections
64 B aligned, ≥ 1 MiB sections 4 KiB aligned → per-64 KiB block hash table.
Unknown REQUIRED section ⇒ refuse; unknown optional ⇒ skip. Big-endian host ⇒
`GRAPH_LITE_ERR_UNSUPPORTED` (also fix: status code 10 has no message,
`graph-lite/src/version.cpp:34-37`). Base segment sections map 1:1 to 02's arrays;
load = verify + point spans into the mapping.

## Tests

| Kind              | What                                                                                                                                                                                    |
| ----------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Golden            | Byte-exact encode of a fixed graph; fixture checked in; repurpose or delete `persistence_v2.bin`.                                                                                       |
| Truncation sweep  | Existing sweep in `persistence_test.cpp` ported to v2 (every prefix length refused).                                                                                                    |
| Bit-flip sweep    | Flip each byte of a small file ⇒ `CORRUPT` with block offset, never a crash.                                                                                                            |
| Fuzz              | `fuzz_load` (bytes → load), `fuzz_roundtrip` (op stream → save → load → equal). libFuzzer + ASan; seed corpus checked in; CI 60 s per target per PR, 30 min nightly.                    |
| Crash consistency | Fork, kill child at every fsync/rename step via the existing failure-injection shim (`tests/graph-lite/persistence_failure_injection.cpp`); parent asserts old-or-new file, never torn. |
| Windows           | `graph_lite_persistence_windows_test` currently never runs — wire into the Windows CI lane in 24.                                                                                       |
| Big file          | > 256 MiB synthetic file loads (cap removed), RSS growth ≈ 0 before first touch.                                                                                                        |

## Done when

- v2 is the only format; v1 refused with a message naming the fix (re-save).
- Fuzz targets run in CI; 24 h local fuzz run finds nothing (record in status evidence).
- Warm load of a 5M-edge file ≤ 60 ms (page cache), checksums included.
