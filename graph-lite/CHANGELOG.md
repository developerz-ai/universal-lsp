# Changelog

Notable changes to **graph-lite**, which is versioned and released on its own
(`graph-lite-vX.Y.Z` tags).

Each release section below is written by the release PR from the conventional
commit subjects that touched `graph-lite/` since the previous release; do not
edit one by hand.
Versioning: [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## 0.1.x and earlier: before the first release

Hand-written while there was no release automation. No 0.1.0 or 0.0.1 was ever
tagged or published; 0.2.0 is the first release and contains all of it.

- Persistence v1 (#46, #51, #52): `graph_lite_save` / `graph_lite_load` /
  `graph_lite_format_version`; a pinned, checksummed format
  ([persistence.md](../docs/graph-lite/persistence.md)) with atomic replacement on
  POSIX and Windows; a single corrupted byte is reported at its exact offset.
- Shared-library exports restricted to the public C entry points, guarded by
  `scripts/lint/graph-lite-exports.ts` (#29).
- Direction-aware filtered any-path and unweighted shortest-path queries (#28).
- BFS and DFS traversal (#27).
- Cursor handles and the `END` status code in the C ABI (#24).
- Stable-id node and edge model with typed properties stored apart from adjacency
  (#23), on contiguous forward + reverse adjacency storage (#22).
- `0.1.0` — synchronized build, public-header, and runtime version reporting,
  plus startup detection of header/binary version incompatibility (#31).
- `0.0.1` — public surface established as a **C ABI** (`graph-lite.h`): C linkage,
  opaque handles, integer status codes. `graph-lite.hpp` is header-only C++
  ergonomics over it and exports nothing of its own. A C translation unit in the
  suite is compiled as C and linked, so the header cannot stop being C-compatible
  silently. Version and status-code entry points only; the node/edge model,
  storage, traversal and persistence land in build phase 1.
  ([ADR 0004](../docs/architecture/decisions/0004-graph-lite-c-abi.md))
