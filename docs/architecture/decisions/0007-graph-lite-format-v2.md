# 0007 — graph-lite format v2 replaces v1; v1 is refused, not migrated

**Status:** Accepted
**Date:** 2026-12-07

## Context

- Format v1 ([persistence.md](../../graph-lite/persistence.md)) is a packed record
  stream: no alignment, FNV-1a hashes, `fread` of the whole file, then decode and
  rebuild through `restore_node`/`restore_edge` (`graph-lite/src/store.hpp:135-140`).
  It cannot be mmapped — records are unaligned and do not match any in-memory array.
- v1 caps files at 256 MiB (`kMaxFileBytes`, `graph-lite/src/persistence.hpp:24`).
  A 1M-LOC index exceeds that.
- The base segment from [0006](0006-graph-lite-csr-base-delta-overlay.md) is a set of
  flat arrays; the format can be those arrays.
- Pre-release: no embedder outside this repository has persisted a v1 file.
- `GRAPH_LITE_ERR_UNSUPPORTED` (= 10, `graph-lite/include/graph-lite.h:94`) has no
  entry in the message table (`graph-lite/src/version.cpp:34-37` stops at 9).

## Decision

| Element       | v2                                                                                                                                          |
| ------------- | ------------------------------------------------------------------------------------------------------------------------------------------- |
| Header        | 64 B: magic `GLGF`, version `2`, flags, section count, total size, xxh3-64 of the header                                                    |
| Section table | One row per section: `{kind, flags (bit 0 = REQUIRED), offset, length, elem_size, count, xxh3-64}`                                          |
| Alignment     | Every section 64 B aligned; sections ≥ 1 MiB 4 KiB aligned (page-mappable)                                                                  |
| Integrity     | xxh3-64 per section **and** per 64 KiB block (block table), so corruption is reported with a block offset                                   |
| Endianness    | Little-endian only. A big-endian host gets `GRAPH_LITE_ERR_UNSUPPORTED`                                                                     |
| Unknown kind  | REQUIRED ⇒ refuse; optional ⇒ skip                                                                                                          |
| Load          | mmap (POSIX `mmap`, Windows `MapViewOfFile`), eager checksum verify, then base arrays point into the mapping. No decode, no rebuild         |
| Size cap      | Removed. Bounded only by address space and the file's own validated counts                                                                  |
| v1            | Refused with `GRAPH_LITE_ERR_VERSION_MISMATCH`; the message names the fix (re-save from source). No reader kept                             |
| Hash          | xxHash vendored inside `graph-lite/third_party/xxhash/` (BSD-2) — graph-lite's only vendored file, so standalone builds stay self-contained |

Atomic replace on save (`graph-lite/src/persistence_replace*.cpp`) is unchanged.
The `UNSUPPORTED` message-table gap is fixed in the same change.

## Consequences

- Warm load of a 5M-edge file target: ≤ 60 ms from page cache, checksums included.
  RSS grows only with pages touched.
- Eager verify reads every byte once per load; accepted, because silent corruption
  is the worst failure (spec §13). Lazy verify is rejected below.
- Fuzzing (`fuzz_load`, `fuzz_roundtrip`) and fork-and-kill crash-consistency tests
  become required for this format, per spec §5.3.
- The section table is the extension point: new optional sections need no version
  bump; a new REQUIRED section does.
- After the first release the v2 layout is a one-way door, like v1 was meant to be.

## Alternatives rejected

- **Keep a v1 reader beside v2.** Two decode paths for the highest-risk subsystem,
  for files only this repository's tests ever wrote. One path, replaced completely.
- **Lazy (on-touch) checksum verification.** A corrupt page is then found mid-walk,
  after results were returned. Fails the data-integrity requirement.
- **Endian-neutral encoding with byte swaps.** Every supported target is
  little-endian; swapping forfeits mmap for a platform nobody ships on.
- **FNV-1a kept.** Byte-at-a-time; at multi-GB sizes the hash dominates load time.
  xxh3-64 is an order of magnitude faster per byte with better distribution.
- **A general container (SQLite, FlatBuffers, Cap'n Proto).** Adds a dependency to
  a dependency-free library, and none maps CSR arrays as-is.
