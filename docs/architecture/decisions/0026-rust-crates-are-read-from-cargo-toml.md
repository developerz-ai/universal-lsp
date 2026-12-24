# 0026 — A Rust crate is what Cargo.toml says, read as data

**Status:** Accepted
**Date:** 2026-12-22

## Context

A Rust path starts in a crate, and which files are a crate, and what another crate is
called, is written in `Cargo.toml` alone. Without it the engine took `src/lib.rs` and
`src/main.rs` for roots and matched a crate's name to a directory's, so no call from
`tests/`, `benches/`, `examples/`, `src/bin/` or `src/main.rs` to the package's own library
was certain, and none between the members of a workspace.

`rust-analyzer` gets this from `cargo metadata`. Running cargo is out (no external process
at runtime), and so is a network: a registry's index, a git dependency.

## Decision

`Cargo.toml` is a **project file** like `go.mod` and `tsconfig.json`: read as data by the
resolver, a change of what is read re-resolves every file, and it is no source file, so it
has no symbols. `analysis/src/resolve` has three layers, each knowing the one below:

| File                 | Knows                                                                            |
| -------------------- | -------------------------------------------------------------------------------- |
| `toml.hpp`           | TOML, all of it: inline tables, dotted keys, arrays of tables                    |
| `cargo_manifest.hpp` | what one manifest says: package, targets, dependencies, workspace                |
| `cargo_crates.hpp`   | the files each target starts in, and which crate a name is to the code of a file |

What is read, and what it decides:

- **Targets**: `[lib]`, `[[bin]]`, `[[test]]`, `[[example]]`, `[[bench]]`, `build`, and the
  ones cargo discovers by place, with `autobins` and the like. A 2015 package that declares
  one kind by hand discovers no other of it.
- **Names**: a package's own library, to all of its targets but the build script; then its
  dependencies (normal, dev, build, per target), `package =` renames, `workspace = true`
  through the workspace's root. A path leads to a manifest here, or the crate is known and
  outside. Whether a dev-dependency is named from `src/` is not checked: rustc refuses it,
  and one name is one crate either way.
- **Edition**, for where a `use` path starts: 2015's at the crate's root, later ones where
  they are written.
- **Visibility** then holds across crates: only what is `pub`, by a public path or a
  re-export, is an answer in another crate.

What cargo would have to evaluate is **in doubt**, and what comes out of it a candidate: a
`[patch]` with a path (whether it applies is a matter of versions), and two dependencies of
one name for two targets. Features, `cfg` and versions choose nothing here. A manifest that
does not read decides nothing: the files under it fall back to what their layout shows, and
nothing across crates is certain.

`[workspace] members` and `default-members` are not read. They say what `cargo build` builds
from the root, never what a name means: a path dependency on a directory no glob lists is
the same crate. `exclude` is read, for it decides where `workspace = true` looks.

The macros are part of the same names. A macro of another crate is found at its root when
it is `#[macro_export]`ed, `$crate` is the crate the macro is written in, and one an
`#[macro_use] extern crate` brings is a candidate: which of its macros the text takes is
decided by order.

## Consequences

- A certain edge crosses crates, and never lands on what the other crate keeps private.
- A `Cargo.toml` in the workspace is no longer listed as a TOML file, and `search` finds
  none of its keys. `Cargo.lock` still is one.
- One more reader of TOML. The engine's `toml_lite` reads `ulsp.toml` and refuses inline
  tables on purpose; it stays in the engine, which analysis does not depend on for this.
- A target whose root is written by a build script, or a crate a registry has under
  `~/.cargo`, is not here: its names are outside, never matched to something of theirs.

## Alternatives rejected

- **`cargo metadata`.** An external process, a network, and a machine that has cargo. It is
  the one thing this product does not do.
- **A TOML library.** `toml++` is 17 000 lines of header for the 300 needed here, and the
  parts a manifest uses are the easy ones. A second consumer would change this.
- **Extending `toml_lite`.** Its refusals are the point: a user's config that uses what it
  does not read fails loudly. A manifest is somebody else's file and has to read.
- **Guessing from the layout alone** (a directory with a `src/lib.rs` is a crate of its
  name). That was the old rule: wrong for `[lib] name`, for renames, for two crates with a
  `util`, and it named a crate the package does not depend on. It is left only for files
  with no manifest above them.
