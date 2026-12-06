# Persistence

> Format version 1 is pinned for writing and reading. This is the highest-risk
> subsystem in the library and gets the most testing investment.

## The format follows the layout

The in-memory representation is CSR-style: flat, contiguous arrays. The persisted
format is structurally the same thing. A reload should be close to a read or an
`mmap` plus a header check — not a deserialize-and-rebuild pass. Callers that
restart often (the motivating workload restarts constantly) pay the load cost on
every start, so it has to be near-free.

The on-disk layout is a **one-way door** the moment anything outside a test
writes a file. Version 1 below is that first commitment. A loader refuses a
file whose version is newer rather than reading it optimistically: no array is
examined until the header version has been accepted.

## Version 1 byte layout

Every integer is little-endian. Offsets are from the start of the file. There
is no padding and no alignment hole. The header is 64 bytes.

| Offset | Size | Field          | Notes                                               |
| ------ | ---- | -------------- | --------------------------------------------------- |
| 0      | 4    | magic          | ASCII `GLGF`                                        |
| 4      | 4    | namespace      | ASCII `GLGF`                                        |
| 8      | 2    | version        | `1`, unsigned; checked before any array is read     |
| 10     | 2    | flags          | bit 0 = checksum present; all other bits zero in v1 |
| 12     | 4    | reserved       | zero in v1; non-zero is refused                     |
| 16     | 8    | total size     | complete file length in bytes, footer included      |
| 24     | 8    | header hash    | FNV-1a 64-bit digest of bytes 0..23                 |
| 32     | 8    | node count     | number of node records                              |
| 40     | 8    | edge count     | number of edge records                              |
| 48     | 8    | property count | number of property records                          |
| 56     | 8    | string bytes   | byte length of the string pool                      |

The arrays follow the header in this order, each record packed with no padding:

| Array   | Record                                                                                                                                                                      |
| ------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| nodes   | id `u64`, tag `u64` (16 bytes)                                                                                                                                              |
| edges   | id `u64`, from `u64`, to `u64`, tag `u64` (32 bytes)                                                                                                                        |
| props   | owner kind `u8` (0 node, 1 edge), value kind `u8` (0 int, 1 double, 2 bool, 3 string), owner id `u64`, key offset `u32`, reserved `u32` (zero), value slot `u64` (26 bytes) |
| strings | counted bytes; keys and string values are NUL-terminated slices in property order, with each key followed by its string value if any, without sharing or unused bytes       |
| footer  | next node id `u64`, next edge id `u64`, four `u64` FNV-1a hashes, then a file hash `u64` over all preceding bytes (56 bytes)                                                |

Counts and offsets are validated against the actual file length before any
record is read. For string values, the value slot is an absolute `u32` offset into the string
pool (zero-extended); for the other kinds it is the value itself: int64 two's
complement, IEEE-754 binary64, or 0/1 for bool. Ordering is by ascending id
within the node and edge arrays; property order is by owner kind, owner id and
key. Strings are appended in property order, key then value. A v1 file with no
checksum flag is a truncated or foreign file and is refused.
The next IDs preserve allocation history even when the highest issued IDs were
removed. Each must be nonzero and greater than every live ID of its kind.

Section hashes are checked before structural relationships. When a section hash
fails, the decoder can locate a single changed byte by reversing the hash. Other
damage or hash collisions can prevent exact localization. The golden
`persistence_v1.bin` fixture pins these bytes. Newer versions are rejected.

## Public surface and errors

The on-disk representation does not leak into `graph-lite.h`: paths and output
pointers only, no struct layouts or endianness helpers. The additive entry
points are `graph_lite_save`, `graph_lite_load` and
`graph_lite_format_version`. A failed load never publishes a partial graph:
`*out` stays null.

Loading is limited to files of at most 256 MiB before section checksums are scanned.
Saving also refuses images larger than 256 MiB before replacing the destination.
Larger files return `GRAPH_LITE_ERR_OUT_OF_MEMORY` with `error_offset` set to the
total size field (offset 16). This bounds work on untrusted files as well as memory use.

The optional `uint64_t* error_offset` out parameter names the byte that failed
validation: the version field for a newer file, the exact damaged byte for a
single-byte v1 section corruption, the start of a section that
cannot be localized exactly, or the first missing byte for a truncated file.
Status codes
are the existing `GRAPH_LITE_ERR_VERSION_MISMATCH`, `GRAPH_LITE_ERR_CORRUPT`,
`GRAPH_LITE_ERR_IO` and `GRAPH_LITE_ERR_INVALID_ARGUMENT`; codes are never
renumbered because bindings pin them.

## Silent corruption is the failure mode that matters

An embedded store that crashes has told you something. One that returns a plausible
wrong answer has not, and the caller will build on it. So:

- **Checksums over the arrays**, verified on load. A corrupted file must fail to
  open, loudly, naming the offset.
- **Atomic replacement**, not in-place rewriting: write beside, flush, rename.
  A save writes a complete file with its footer into a temporary file in the
  destination directory, flushes it, and publishes it with one rename. Readers
  already using the old snapshot continue to read it; a reader opening the path
  after replacement sees the complete new snapshot. There is no missing-file
  interval during replacement. Destination basenames accept only ASCII
  letters, digits, `.`, `_` and `-`. Names beginning with `graphlite` after removing
  punctuation and folding ASCII case, and names beginning with `g` followed by seven
  hexadecimal digits after the same normalization, are reserved and return `GRAPH_LITE_ERR_IO`.

  **Windows:** `FlushFileBuffers` flushes the staged file before a same-volume
  rename creates the destination only if the name is absent. Publication uses
  `NtSetInformationFile` with `FileRenameInformationEx` and
  no replacement flags, because the `SetFileInformationByHandle` wrapper
  refuses a non-null `RootDirectory` with `ERROR_INVALID_PARAMETER` and would resolve
  the destination by name a second time. If the filesystem refuses the rename,
  save returns `GRAPH_LITE_ERR_IO`. There is no copy fallback and no guarantee
  that the directory entry survives power loss.

  The destination directory is pinned by handle before the first byte is written, and
  both the staged file and the publication are opened relative to that handle. A
  junction or other reparse point retargeted inside the destination path while a save
  is in flight therefore cannot move the staged file or redirect the rename: the save
  keeps addressing the directory it opened.

  Windows refuses every existing destination with `GRAPH_LITE_ERR_IO`, without
  changing its bytes or security. Publication also refuses a name created while
  staging: the kernel rename has no replace-if-exists flag. Checking an open
  destination handle or copying its DACL cannot synchronize with name replacement
  or a concurrent permission revocation, so Windows deliberately does not support
  overwrite. Callers must choose a fresh destination name; deleting an existing
  snapshot first would sacrifice atomicity and is not a safe overwrite protocol.
  New files receive a protected owner-only DACL before any bytes are written,
  regardless of inherited directory grants. Before creating any staging entry,
  `GetVolumeInformationByHandleW` checks the pinned directory's volume for
  `FILE_PERSISTENT_ACLS`. A failed query or missing support (including FAT and
  exFAT) returns `GRAPH_LITE_ERR_IO`; a supplied DACL alone is not protection
  on those filesystems. POSIX replacement is unchanged.

  These Windows guarantees are covered by `tests/graph-lite/persistence_windows_test.cpp`,
  which is registered only under `if(WIN32)` and therefore runs only on a Windows build.
  The repository's CI has no Windows job, so those tests are compiled by cross-compilation
  but not executed by the gate; treat a Windows regression as unverified until a Windows
  runner exists.

  **POSIX:** Saves use a private staging directory with an eight-character
  DOS-compatible name, so VFAT does not create an alternative short alias for it.
  Filesystem aliases of the staging directory are detected before any file bytes
  are written. A directory open failure leaves the old file intact. The parent
  directory is synced after rename; a sync failure reports an error but can leave
  the complete new file visible without confirmed durability. Existing destinations
  with group or other access, a different owner, or a non-regular file type are
  rejected before replacement.
  The destination directory must be owned by the caller and not writable by group
  or others, including when creating a new file. On macOS, extended ACLs on the
  directory or existing destination are refused, and full device flushes are
  required for both the staged file and the destination directory.
- **A file is either the old state or the new state.** Never a third thing.

## Testing investment

Disproportionate, deliberately, relative to the traversal algorithms — the
algorithms fail visibly, this fails invisibly.

| Test                  | Asserts                                                                     |
| --------------------- | --------------------------------------------------------------------------- |
| Reader fuzzing        | No malformed or truncated input can crash, hang, or read out of bounds.     |
| Truncation sweep      | Cut the file at every offset; every result is a clean refusal.              |
| Crash consistency     | Interrupt a write at every offset; reopen; state is old-or-new.             |
| Round-trip properties | Save/load of a generated store preserves every node, edge, property and id. |
| Version refusal       | A file stamped with a newer format version is refused, not guessed at.      |
