# Language bindings

graph-lite's contract is the C header, `graph-lite.h`. A binding is a wrapper
that loads the shared library through its runtime's foreign-function interface
and gives that header an idiomatic face. Four ship in [`bindings/`](../../bindings/):

| Language   | Package               | FFI          | Compiled step         | Tested with  |
| ---------- | --------------------- | ------------ | --------------------- | ------------ |
| Python     | `graph_lite`          | `ctypes`     | none                  | `unittest`   |
| Ruby       | `graph_lite`          | `fiddle`     | none                  | `minitest`   |
| JavaScript | `graph-lite` (Bun)    | `bun:ffi`    | none                  | `bun test`   |
| Rust       | `graph-lite` + `-sys` | `extern "C"` | links `libgraph-lite` | `cargo test` |

Every one binds the **whole** ABI — model, properties, cursors, traversal,
paths, filters, snapshots, id reservation, batches, compaction, persistence and
the whole-graph algorithms — and a guard keeps it that way
([below](#the-coverage-guard)). There is no C or C++ shim in any of them.

Not shipped: Go (cgo) and Node.js. Neither toolchain's FFI could be tested
where these were written, and an untested binding is a guess.

## One shape, four languages

| Concept            | Python                       | Ruby                           | JavaScript (Bun)                   | Rust                           |
| ------------------ | ---------------------------- | ------------------------------ | ---------------------------------- | ------------------------------ |
| Ids and tags       | `int`                        | `Integer`                      | `bigint` out, `bigint`/`number` in | `u64`                          |
| Release a handle   | `with`, `close()`, collector | `open { }`, `close`, finalizer | `using`, `close()`, collector      | `Drop`                         |
| Failure            | `GraphLiteError` subclasses  | `GraphLite::Error` subclasses  | `GraphLiteError` subclasses        | `Result<T, Error>`             |
| Status code        | `error.status`               | `error.status`                 | `error.status`                     | `error.status.code()`          |
| Cursor, traversal  | iterator                     | `Enumerable`                   | iterator                           | `Iterator`                     |
| No path            | `None`                       | `nil`                          | `null`                             | `Ok(None)`                     |
| Enumerations       | `IntEnum`                    | `:name` literals               | string names                       | `enum`                         |
| Read-only snapshot | `Graph` that refuses writes  | `Graph` that refuses writes    | `Graph` that refuses writes        | `Snapshot` (`Sync`, no `&mut`) |

What holds everywhere:

- **A handle is released exactly once.** Explicit close is idempotent; a handle
  that is simply dropped is released by the runtime's collector or finalizer.
  Using a closed handle raises the binding's own closed-handle error — it never
  reaches the library, where a stale pointer is undefined behaviour. Rust has
  no closed state: ownership makes it unrepresentable.
- **Every non-OK status becomes a native error carrying the integer code**, the
  name of the C entry point that refused, and the library's own text. Two calls
  add detail: a failed save or load carries the byte `offset`, a refused batch
  the zero-based index of the refused operation (`batch_index` / `batchIndex`).
  `END` and `NO_PATH` are answers, not failures: the first ends iteration, the
  second is the "no path" value in the table above.
- **Values the C types cannot carry are refused before the call.** A negative
  or too-large id, a non-integer where an integer is due, a key or string with
  an embedded NUL: each raises in the caller's language instead of being wrapped
  or truncated on the way down.
- **A property's value kind follows the native type.** Integer, float, boolean
  and string map to the four value kinds, and a read returns the same native
  type. JavaScript has one number type, so there `bigint` is the integer kind
  and `number` the double kind, in both directions.
- **Caller-buffer listings are hidden.** Where the ABI takes a buffer and a
  capacity, the binding asks for the size, allocates and returns a native list.
  The whole-graph algorithms use the same size query, so their result buffers
  hold the nodes a filter admits, not every node in the graph.
- **Snapshots, cursors and traversals outlive their graph**, as the ABI
  promises; no binding keeps a hidden reference to the source.

Strings are UTF-8 in both directions, byte for byte: a leading U+FEFF is data
and survives a round trip, and a JavaScript string with an unpaired surrogate is
refused (UTF-8 cannot carry it, and substituting U+FFFD would collide with a
real one). A stored string that is not valid UTF-8
(written by another embedder) fails to decode in Python, Ruby marks it UTF-8
without validating, JavaScript substitutes U+FFFD, and Rust returns an error.

## Loading the library

Python, Ruby and JavaScript load at first use, in this order:

1. the path given to `load_library(path)` / `loadLibrary(path)`;
2. the `GRAPH_LITE_LIBRARY` environment variable — the library's full path;
3. the platform loader's own search for `libgraph-lite.so`,
   `libgraph-lite.dylib` or `graph-lite.dll`.

Only an explicit path (1 or 2) is resolved to a file. The fallback name is
handed to the platform loader untouched, so the bindings themselves never look
in the working directory. The platform's own rules still apply to that search:
on Linux an empty entry in `LD_LIBRARY_PATH` (a leading, trailing or doubled
`:`) means the working directory; on Windows the DLL search order can reach the
working directory when earlier locations miss. Where that matters, give the
library's full path (1 or 2): it is the only way to pin the file loaded.

Every entry point is bound at load. A library that lacks one — an older build —
fails right there with an error naming the fix, never later at the first call
that happens to need it.

The library is bound **once per process**. Naming the bound library again is a
no-op; naming a different one raises an error that gives both paths, because a
live handle belongs to the library that made it and must never reach another
build's code. Choose the library before the first call. In Python and Ruby the
check, the bind and the publication happen under one lock, so two threads
making a first load of different builds cannot both win.

Rust links at build time. With `GRAPH_LITE_LIBRARY` set, `graph-lite-sys` links
that exact file, not whichever `libgraph-lite.*` sits beside it; unset, the
linker's own search finds `graph-lite`. At run time the loader resolves the
library by the name recorded inside it, so its directory must be on the loader
path (`LD_LIBRARY_PATH`, `DYLD_LIBRARY_PATH` or `PATH`) for an uninstalled
build. On Linux the Rust suite checks that the file it actually loaded is the
selected one and fails otherwise. On Windows the file must be named
`graph-lite.dll`; any other name is refused at build time.

No binding pins a library version. Call `check_version` / `checkVersion` at
startup if an exact match matters to you; the ABI is additive, so a newer
library serves an older binding.

## A taste

```python
import graph_lite as gl

with gl.Graph() as graph:
    a, b = graph.add_node(1), graph.add_node(1)
    graph.add_edge(a, b, 7)
    graph.set_property(gl.Kind.NODE, a, "name", "first")
    assert list(graph.traverse(a, max_depth=3)) == [a, b]
    graph.save("graph.bin")
```

```ruby
require "graph_lite"

GraphLite::Graph.open do |graph|
  a = graph.add_node(1)
  b = graph.add_node(1)
  graph.add_edge(a, b, 7)
  graph.set_property(:node, a, "name", "first")
  graph.traverse(a, max_depth: 3).to_a # => [a, b]
  graph.save("graph.bin")
end
```

```ts
import { Graph } from 'graph-lite';

using graph = new Graph();
const a = graph.addNode(1);
const b = graph.addNode(1);
graph.addEdge(a, b, 7);
graph.setProperty('node', a, 'name', 'first');
[...graph.traverse(a, { maxDepth: 3 })]; // [a, b]
graph.save('graph.bin');
```

```rust
use graph_lite::{Graph, Kind, Walk};

let mut graph = Graph::new()?;
let a = graph.add_node(1)?;
let b = graph.add_node(1)?;
graph.add_edge(a, b, 7)?;
graph.set_property(Kind::Node, a, "name", "first")?;
let walk = Walk { max_depth: Some(3), ..Walk::default() };
assert_eq!(graph.traverse(a, &walk)?.collect::<Vec<_>>(), [a, b]);
graph.save("graph.bin")?;
```

## Threads

The library's contract carries over unchanged: a writable graph has one writer,
which the caller serializes, and a snapshot is read-only and may be read from
any number of threads at once.

Closing is the one thing the bindings add protection for. Python and Ruby
release their interpreter lock during a native call, so one thread can close a
handle while another is inside a call on it. There the native release waits:
`close` marks the handle closed at once (new calls raise the closed-handle
error) and the library's destroy runs when the last call in flight returns.
Every handle a call is given is held this way, a filter or a batch included.
Bun runs one thread per object graph, so the question does not arise. In Rust
the compiler holds you to all of it: writes take `&mut self`, `Graph` is `Send`
but not `Sync`, `Snapshot` is `Sync` and exposes reads only, and nothing can be
dropped while borrowed.

## Ownership

A wrapper is the only owner of its native handle, and there is no way to make a
second one: no public constructor takes a pointer (adoption is private to
`load`, `snapshot` and `traverse`), and a Ruby handle refuses `dup` and `clone`.
Where a call takes another handle (a batch to apply, a filter), Python and
Ruby check its type first: an integer or a handle of the wrong kind raises
instead of being marshalled as a pointer. In
JavaScript, option objects and iterables are read into plain values before a
handle is borrowed for the call, so a getter that closes the graph produces the
closed-handle error instead of a call on freed memory.

## Testing

Each binding's tests load a real, built shared library — none of them mocks the
ABI. Build the library, then run every suite through one script:

```bash
cmake -S graph-lite -B build/graph-lite-standalone -G Ninja
cmake --build build/graph-lite-standalone
GRAPH_LITE_LIBRARY="$PWD/build/graph-lite-standalone/libgraph-lite.so" \
    tests/graph-lite/bindings/run.sh                  # all suites
GRAPH_LITE_LIBRARY=... tests/graph-lite/bindings/run.sh python ruby   # some
```

Suites: `abi`, `python`, `ruby`, `javascript`, `rust`. A suite whose toolchain
is missing fails; it is never skipped.

CI runs all of them in the release-smoke job, against the standalone library.
They are deliberately not CTest suites: they need the library's path in the
environment, they load it into another runtime's process (which a sanitized
build cannot be), and each needs a toolchain the C++ trees do not.

### The coverage guard

`abi` is [`tests/graph-lite/bindings/abi_coverage.test.ts`](../../tests/graph-lite/bindings/abi_coverage.test.ts).
It parses every `GRAPH_LITE_API` declaration out of the public headers and, for
each binding, fails when an entry point

- is exported by the header but **not bound**;
- is bound with a **different shape** — parameter count, or the width class of
  any parameter or of the return value (pointer, `i32`, `u16`, `u32`, `u64`,
  `i64`, `f64`, `usize`, `void`);
- is declared but **never called** by the wrapper;
- is bound but **no longer exported**.

So adding to `graph-lite.h` fails this suite until all four bindings carry the
new entry point. The steps:

1. Add the declaration to the binding's one ABI file — `graph_lite/_abi.py`,
   `lib/graph_lite/abi.rb`, `src/abi.ts`, `graph-lite-sys/src/lib.rs`.
2. Wrap it in the idiomatic layer and cover it in that binding's test.
3. Run `tests/graph-lite/bindings/run.sh`.

A new C type in a signature needs a width class in
`tests/graph-lite/bindings/abi_header.ts` first; the guard refuses to guess one.

A call site is matched in code, in the wrapper's own idiom; a comment or a
docstring that mentions an entry point does not count. The umbrella header is
scanned as well as the area headers, and the Rust aliases take their widths
from their own `pub type` declarations.

What the guard cannot see: an enumerator's value, a pointer's direction or
pointee, and the 32-bit `float` behind the PageRank score array. Those are
pinned by the per-language tests.

## Before one can be published

None is on a registry. `graph-lite` (PyPI, npm, crates.io), `graph-lite-sys` and
`graph_lite` (RubyGems) named no package there on 2026-12-28.

What all four lack:

- **The library.** A release holds the sources and no built library, so whoever
  installs a package has to compile one and name it in `GRAPH_LITE_LIBRARY`. Either a
  release carries a library for each platform, or each package does.
- **A version that moves.** They say 0.2.1, whatever the library's is: a release
  writes the header and `graph-lite/CMakeLists.txt` only.
- **A README and the licence text** in the package's own directory.
- **A run on macOS and Windows** ([limits](#limits)).

And each its own:

| Package    | Missing in its metadata                                                                   |
| ---------- | ----------------------------------------------------------------------------------------- |
| Python     | `readme`, `authors`, `urls`                                                               |
| Ruby       | `homepage` and `metadata`; `files` takes `lib/` alone, so a licence would be left out     |
| JavaScript | `repository`; it ships TypeScript for Bun and should say so where it is found             |
| Rust       | `repository`, `readme`; `graph-lite-sys` goes first, `graph-lite` names it by its version |

## Limits

- Tested on Linux x86-64. Nothing is known to be platform-specific beyond the
  library's file name, but macOS and Windows runs have not happened.
- The JavaScript binding is for Bun. `bun:ffi` does not exist under Node.js.
- The Rust crates link dynamically; there is no static-link feature.
- None of the packages is published to a registry yet.
