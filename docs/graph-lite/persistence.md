# Persistence

> Format version 2 is pinned for writing and reading. Version 1 files are refused,
> not migrated. This is the highest-risk subsystem in the library and gets the most
> testing investment.

## The format is the layout

The in-memory base segment is a set of flat CSR arrays; the persisted format is
those arrays, aligned, plus a table that says where each one is. A load maps the
file, verifies every byte, checks the structure, and points the base arrays into
the mapping. Nothing is decoded and nothing is rebuilt except small derived
indexes (the id rank bitmaps, the tag lookup tables) and the property columns.
The overlay starts empty. Callers that restart often pay the load cost on every
start, so it has to be near-free.

The on-disk layout is a **one-way door** the moment anything outside a test
writes a file. A loader refuses a file whose version differs rather than reading
it optimistically: no section is examined until the header version has been
accepted. The magic and the version field sit at the same offsets in every
version, so every version is refused at the same byte.

## Version 2 byte layout

Every integer is little-endian. Offsets are from the start of the file. A
big-endian host refuses both save and load with `GRAPH_LITE_ERR_UNSUPPORTED`:
the arrays are mapped as they lie, and byte-swapping them would forfeit the map.

```
header (64 B) | section table (64 B per row) | sections, aligned | block table
```

### Header

| Offset | Size | Field        | Notes                                                  |
| ------ | ---- | ------------ | ------------------------------------------------------ |
| 0      | 8    | magic        | ASCII `GLGFGLGF`                                       |
| 8      | 2    | version      | `2`, unsigned; checked before anything else is trusted |
| 10     | 2    | flags        | zero                                                   |
| 12     | 4    | row count    | section table rows, block table included; at least 1   |
| 16     | 8    | total size   | complete file length in bytes                          |
| 24     | 8    | next node id | the node id counter, above every stored node id        |
| 32     | 8    | next edge id | the edge id counter, above every stored edge id        |
| 40     | 8    | reserved     | zero                                                   |
| 48     | 8    | table hash   | xxh3-64 of every row of the section table              |
| 56     | 8    | header hash  | xxh3-64 of bytes 0..55                                 |

The id counters preserve allocation history even when the highest issued ids
were removed: ids are never reused across a save and load.

### Section table

One 64-byte row per section, starting at offset 64, in file order:

| Offset | Size | Field     | Notes                                         |
| ------ | ---- | --------- | --------------------------------------------- |
| 0      | 4    | kind      | which array this is (table below)             |
| 4      | 4    | flags     | bit 0 = REQUIRED; every other bit zero        |
| 8      | 8    | offset    | where the section starts                      |
| 16     | 8    | length    | bytes; always `count * elem size`             |
| 24     | 4    | elem size | bytes per element; fixed for every known kind |
| 28     | 4    | reserved  | zero                                          |
| 32     | 8    | count     | elements                                      |
| 40     | 8    | hash      | xxh3-64 of the section's bytes                |
| 48     | 16   | reserved  | zero                                          |

**Placement is canonical.** Each section starts at the next multiple of its
alignment after the bytes before it end — the table's end for the first section,
the previous section's end for every other: 64 bytes, or 4096 bytes for a section
of 1 MiB or more, so large arrays are page-mappable. A first section of 1 MiB or
more therefore starts at byte 4096, not right after the table. The gap bytes are zero and are checked one by one. The block table
is the last row and the last bytes of the file; nothing follows it.

**Unknown kinds.** A row whose kind this reader does not know is verified like any
other. If it is optional (REQUIRED clear) it is then skipped and its pages are
released; if it is REQUIRED the file needs a newer reader and the load returns
`GRAPH_LITE_ERR_VERSION_MISMATCH` at the row's kind field. Adding an optional
section needs no version bump; adding a REQUIRED one does.

### Sections

N nodes, E edges, Cn node tag codes, Ce edge tag codes. A node's dense index is its
position in `node ids`; an edge's is its position in `edge ids`. Tags are stored as
codes into the tag value tables.

| Kind | Name                 | Elem | Count                | Contents                                        |
| ---- | -------------------- | ---- | -------------------- | ----------------------------------------------- |
| 1    | node ids             | 8    | N                    | strictly ascending, non-zero                    |
| 2    | node tags            | 4    | N                    | tag code per node, below Cn                     |
| 3    | edge ids             | 8    | E                    | strictly ascending, non-zero                    |
| 4    | edge from            | 4    | E                    | source node, dense                              |
| 5    | edge to              | 4    | E                    | target node, dense                              |
| 6    | edge tags            | 4    | E                    | tag code per edge, below Ce                     |
| 7    | out offsets          | 8    | N + 1, or 0 if N = 0 | CSR offsets of the out direction                |
| 8    | out neighbors        | 4    | E                    | target node of each out-slice entry             |
| 9    | out edges            | 4    | E                    | edge of each out-slice entry                    |
| 10   | in offsets           | 8    | N + 1, or 0 if N = 0 | CSR offsets of the in direction                 |
| 11   | in neighbors         | 4    | E                    | source node of each in-slice entry              |
| 12   | in edges             | 4    | E                    | edge of each in-slice entry                     |
| 13   | node tag values      | 8    | Cn                   | the tag of each code, all distinct              |
| 14   | edge tag values      | 8    | Ce                   | the tag of each code, all distinct              |
| 15   | node posting offsets | 8    | Cn + 1               | CSR offsets: the nodes of each tag code         |
| 16   | node posting members | 4    | N                    | dense nodes, ascending within each code         |
| 17   | edge posting offsets | 8    | Ce + 1               | CSR offsets: the edges of each tag code         |
| 18   | edge posting members | 4    | E                    | dense edges, ascending within each code         |
| 19   | properties           | 32   | records              | below                                           |
| 20   | strings              | 1    | bytes                | NUL-terminated keys and string values           |
| 21   | block table          | 8    | blocks               | xxh3-64 per 64 KiB block of every other section |

Each CSR direction is exactly the counting sort of the edges by owner: offsets
start at 0, never decrease and end at E, and a node's slice lists the edges it
owns in strictly ascending order with the matching neighbor. The posting lists
have the same shape keyed by tag code. The writer always stores the canonical
compacted base — a graph with pending overlay work is compacted aside, read-only,
for the save — so one logical graph is always saved as the same bytes. To keep it so, a
load refuses any other numbering of tag codes: codes are numbered in order of
first use, node by node and edge by edge in dense order, and every code is used.
A key offset must name the first byte of a string in the strings section.

A load accepts a little more than a save writes: sections in another order, records
that share a string, a string no record names, optional sections. What it accepts it
holds exactly, and saves back as the one image.

A property record is owner id `u64`, value `u64`, key offset `u64`, owner kind `u8`
(0 node, 1 edge), value kind `u8` (0 int, 1 double, 2 bool, 3 string), then six zero
bytes. The value is int64 two's complement, IEEE-754 binary64 bits, 0 or 1 for a
bool, or for a string the offset of its text in the strings section. Records are
strictly ascending by owner kind, owner id and key bytes, so no owner holds a key
twice, and every owner must exist. The writer appends each key and then its string
value, if any, to the strings section in record order.

### Integrity

- **The header hash** covers the header, **the table hash** covers every row, and
  every row carries the hash of its section.
- **The block table** holds one xxh3-64 per 64 KiB block of every section except
  itself, in row order, each section's blocks starting at the section's first byte.
  Its own hash is in its row.
- **Verification is eager.** A load hashes every byte once, before any section is
  interpreted: the header, the table, the block table against its row hash, and
  every other section block by block. Corruption found later, mid-walk, after
  results were returned, is the failure this format exists to prevent.
- **A reader does not re-hash a data section whole.** Its block hashes already
  cover every one of its bytes, so the row's section hash would hash them a second
  time and prove nothing more. The writer still records it (for tools that read a
  section without the block table); a load does not check it, so a row whose
  section hash alone is wrong, under a valid table hash, loads
  (`BlockHashesAloneVouchForSectionBytes`).
- **Nothing is left for later.** No check waits for the first read of a section: a
  load answers for the whole file or refuses it. What it does not do is look again.
  The arrays stay in the file mapping, so the system may drop a page under memory
  pressure and read it from the disk again. A disk that then gives other bytes is not
  noticed, and one that gives none is a fault (`SIGBUS` on POSIX) in the reading
  thread. A file that is copied instead of mapped (below) has neither risk.
- **Then structure.** Checksums prove the bytes are the bytes the writer hashed, not
  that the writer was honest. Every count, index, order and cross-array relation
  above is checked before the arrays are used, so a crafted file with valid
  checksums is refused like a damaged one.

## Public surface and errors

The on-disk representation does not leak into `graph-lite.h`: paths and output
pointers only, no struct layouts or endianness helpers. The entry points are
`graph_lite_save`, `graph_lite_load` and `graph_lite_format_version`. A failed load
never publishes a partial graph: `*out` stays null.

**No size cap.** v1 refused files over 256 MiB; v2 is bounded only by address space
and by the file's own validated counts: every row must fit inside the file, and
the declared total size must equal the real one before any section is read.

**Loads map the file.** On POSIX with `mmap`, on Windows with `MapViewOfFile`. A
loaded graph's base arrays live in that mapping, which stays alive as long as the
graph's base does; the file's pages count toward resident memory only once read.
On POSIX, sections the graph never reads again (tag value tables, properties,
strings, the block table, ids that follow each other and skipped optional sections)
are released from the process with `madvise(MADV_DONTNEED)` after the load — advice, best effort. On
Windows the call is a no-op and the cache manager decides what stays resident.

**Asked before read.** A page of a mapping that the system cannot supply, because the
disk refuses it or somebody cut the file short meanwhile, is a signal and not an error
code. So on Linux 5.14 and later a load asks for each mebibyte
(`madvise(MADV_POPULATE_READ)`) before it reads it, and a refusal is `IO` like any
other refused read. It costs no extra pass: the call maps the pages the check would
have faulted in. The block table is copied at once, since its hashes are read until the
last section is verified: 8 bytes a block, under a sixteenth of the file however small
its sections are, as each has a row of 64 bytes and starts on a 64-byte boundary. Two
gaps remain, where it is still a signal: an older kernel and macOS, which have no such
question, and a page lost after it was asked for. That is the mebibyte being verified,
and then, while the checks of its structure read the file a second time, all of it.

**Asked again at the end.** What a cut leaves of the last page is no signal: it reads as
zeros from the cut on. So a load keeps the file open until it has an answer, and then
asks for its size once more. A file shorter than it was when it was opened, or whose
size the system does not tell any more, is `IO`, whatever the checks said, on every
POSIX system. A file that is copied is not asked about once the copy has all of it: its
verdict stands.

**One scratch array while checking.** Proving a direction's lists against the
edge rows reads, for every listed edge, both of that edge's ends — at an edge
that is anywhere in the file. The load copies the two end arrays side by side
into memory of its own first (8 bytes an edge, on large pages where the system
gives them), so each listed edge costs one scattered read instead of two, and
asks for the read a few dozen entries ahead. The copy is released before the load
returns; nothing of it is kept. It buys speed only, and it is capped at 64 MiB:
a file of more than 8M edges, or a load that is refused the memory, is checked
against the file's own arrays instead and gives the same answer — the same
graph, or the same refusal at the same offset. A cap, because where memory is
overcommitted a request too large to honour is granted anyway and the process
dies filling it.

**Zero-copy only where the bytes cannot change.** The checksums are verified once,
at load; afterwards the graph indexes its base arrays directly, so those bytes must
never change. A private mapping does not freeze pages it has not yet read, so:

- On POSIX the file is mapped only when it is the caller's own (owner is the
  effective user) and nobody else may write it (no group or other write bit, and on
  macOS no extended ACL). Any other file is read into a private, read-only
  anonymous copy first — once its fixed header has passed, read through the same
  handle — so another user rewriting it after the load changes nothing.
- On Windows the file stays open, denying write sharing, for as long as the graph
  lives: nobody can open it for writing, and a load of a file someone is writing
  fails with `IO`.
- The caller's own mapped file is bound by contract instead: from the start of
  `graph_lite_load` until the loaded graph and every snapshot taken from it are
  destroyed (snapshots share the mapped base), nothing may
  write it in place or truncate it. An in-place edit can change answers the load
  verified; a truncation faults the process on the lost pages. Replace the file —
  write a new one and rename it over the old, which is what `graph_lite_save`
  does — and the mapped graph keeps the old inode and its bytes.

**v1 is refused, not migrated.** A v1 file returns `GRAPH_LITE_ERR_VERSION_MISMATCH`
at offset 8, and `graph_lite_status_string` for that code names the fix: re-create
the file from its source and save it with this library.

The optional `uint64_t* error_offset` names where validation failed:

| Failure                   | error_offset                               |
| ------------------------- | ------------------------------------------ |
| version other than 2      | 8 (`VERSION_MISMATCH`)                     |
| magic byte                | that byte                                  |
| header hash               | 0                                          |
| truncated file            | the first missing byte (the file size)     |
| header field or row field | that field                                 |
| table hash                | 64                                         |
| non-zero gap byte         | that byte                                  |
| damaged section bytes     | the start of the 64 KiB block holding them |
| damaged block table       | the block table's first byte               |
| structural check          | the offending element or record field      |
| unknown REQUIRED section  | its row's kind field (`VERSION_MISMATCH`)  |

On success `error_offset` receives the file size. Status codes are never
renumbered because bindings pin them.

## Silent corruption is the failure mode that matters

An embedded store that crashes has told you something. One that returns a plausible
wrong answer has not, and the caller will build on it. So:

- **Checksums over the arrays**, verified on load. A corrupted file must fail to
  open, loudly, naming the offset. A read the system refuses is
  `GRAPH_LITE_ERR_IO`, never a verdict on the file: only bytes that were read are
  called corrupt.
- **Atomic replacement**, not in-place rewriting: write beside, flush, rename.
  A save writes a complete file, block table included, into a temporary file in the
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
  which is registered only under `if(WIN32)` and therefore runs only on a Windows build:
  in the repository's CI for every change on the main line, and for a pull request whose
  diff names code Windows runs differently.

  **POSIX:** A destination that exists is replaced by one `renameat`. A new one is
  published without overwriting: by `renameat2(RENAME_NOREPLACE)` on Linux, and by a
  hard link on macOS and where the kernel or the filesystem has no such rename
  (NFS, many FUSE mounts); a filesystem with neither returns `GRAPH_LITE_ERR_IO`.
  Saves use a private staging directory with an eight-character
  DOS-compatible name, so VFAT does not create an alternative short alias for it.
  Filesystem aliases of the staging directory are detected before any file bytes
  are written. A directory open failure leaves the old file intact. The parent
  directory is synced after rename; a sync failure reports an error but can leave
  the complete new file visible without confirmed durability. Existing destinations
  with group or other access, a different owner, or a non-regular file type are
  rejected before replacement.
  The destination directory must be owned by the caller and not writable by
  others, including when creating a new file. Group write is accepted only when the
  directory's group is the caller's effective (primary) group, that group lists no
  member but the caller, and, on Linux, the directory carries no POSIX ACL: that is
  the user-private-group layout a umask of `0002` produces, where every directory
  the caller creates is group-writable by a group of one. A directory shared through
  any other group, through a primary group with other listed members, or whose
  group bits are an ACL mask granting named users, is refused. The same rule
  holds on macOS, where accounts usually share the primary group `staff`: a directory
  writable by `staff` is refused (`chmod g-w` it), one writable by a primary group of
  the caller's own is not. On macOS, extended ACLs on the
  directory or existing destination are refused, and full device flushes are
  required for both the staged file and the destination directory.
  Replacing a file there needs an absolute path macOS accepts (`PATH_MAX`, 1024
  bytes), even for a caller who gave a relative one; a longer one is refused.
- **A file is either the old state or the new state.** Never a third thing.

## Testing investment

Disproportionate, deliberately, relative to the traversal algorithms — the
algorithms fail visibly, this fails invisibly.

| Test                    | Asserts                                                                                                      | Where                             |
| ----------------------- | ------------------------------------------------------------------------------------------------------------ | --------------------------------- |
| Golden bytes            | A fixed graph saves to `persistence_v2.bin` exactly; an independent test-side writer reproduces it           | `persistence_test.cpp`            |
| Version refusal         | v1 and newer files are refused at offset 8 before anything else is read                                      | `persistence_test.cpp`            |
| Truncation sweep        | Every prefix of a file is refused at its first missing byte                                                  | `persistence_test.cpp`            |
| Bit-flip sweep          | Flipping any byte is refused at that byte or at the start of its hashed block, never a crash                 | `persistence_load_test.cpp`       |
| Exhaustive damage       | Every bit of every byte flipped and every length cut is refused, on files that fill every section            | `persistence_exhaustive_test.cpp` |
| Damage, right checksums | Every byte changed to six other values and resealed is refused, or is another graph's own file, read exactly | `persistence_exhaustive_test.cpp` |
| Refused reads           | A refused `pread` or page, and a file cut before a part of it is asked for or inside its last page, is `IO`  | `persistence_read_fault_test.cpp` |
| Full disk               | A disk that fills up after any number of bytes keeps the old file and leaves nothing staged                  | `persistence_crash_test.cpp`      |
| Structural refusal      | Checksum-valid files with a bad count, index, order or record are refused at the element                     | `persistence_load_test.cpp`       |
| Reader fuzzing          | No input crashes, hangs or reads out of bounds; inputs are also tried with resealed checksums                | `fuzz/fuzz_load.cpp`              |
| Round-trip fuzzing      | Any graph the API can build saves and loads back equal, to the same bytes                                    | `fuzz/fuzz_roundtrip.cpp`         |
| Crash consistency       | A save killed before any of its filesystem calls leaves the old file or the new one                          | `persistence_crash_test.cpp`      |
| Mapped graph behaviour  | A loaded graph mutates, compacts and saves exactly like one built in memory                                  | `persistence_mapping_test.cpp`    |
| Big file                | A file over 256 MiB loads with near-zero resident growth (label `integration`)                               | `persistence_big_file_test.cpp`   |

The fuzz targets build only with `-DULSP_BUILD_FUZZ=ON` and Clang; see
`tests/graph-lite/fuzz/CMakeLists.txt` for the configure line. Their seed corpora
are checked in and replayed by CTest under the `fuzz` label.
